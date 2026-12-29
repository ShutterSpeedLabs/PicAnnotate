#include "annotationgraphicsview.h"
#include "canvasutil.h"
#include "multipointshapeitem.h"
#include "rectshapeitem.h"
#include "theme.h"

#include "../core/shapeedits.h"
#include "../io/maskpaint.h"

#include <QAbstractSpinBox>
#include <QApplication>
#include <QCursor>
#include <QGraphicsEllipseItem>
#include <QGraphicsPathItem>
#include <QGraphicsPixmapItem>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGuiApplication>
#include <QHash>
#include <QGraphicsSimpleTextItem>
#include <QKeyEvent>
#include <QLineEdit>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QTextEdit>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <utility>

AnnotationGraphicsView::AnnotationGraphicsView(QWidget *parent)
    : QGraphicsView(parent)
    , m_scene(new QGraphicsScene(this))
    , m_imageItem(new QGraphicsPixmapItem)
{
    m_scene->addItem(m_imageItem);
    // Under everything: predictions lie below the shapes, and were hidden behind the
    // image while both had their usual places.
    m_imageItem->setZValue(-1.0);
    setScene(m_scene);
    // In the Select tool a drag on empty canvas selects every shape it touches.
    setDragMode(QGraphicsView::RubberBandDrag);
    setRubberBandSelectionMode(Qt::IntersectsItemShape);
    setRenderHint(QPainter::Antialiasing);

    // Set on the scene as well as via the stylesheet: the area outside the image
    // is painted by the scene, not the viewport, so both need the canvas colour
    // or the letterboxing around a fitted image shows through in a different tone.
    m_scene->setBackgroundBrush(Theme::Color::canvas());
    setBackgroundBrush(Theme::Color::canvas());
    setFrameShape(QFrame::NoFrame);

    // Pointer position and pixel value are reported on every move, not only
    // while a button is down.
    setMouseTracking(true);
    viewport()->setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);

    connect(m_scene, &QGraphicsScene::selectionChanged, this,
            [this] { emit selectionChanged(selectedShapeIndices()); });

    // Grips and hit areas are a few screen pixels wide, so they change with zoom.
    connect(this, &AnnotationGraphicsView::zoomChanged, this, [this] {
        for (RectShapeItem *item : std::as_const(m_rectShapeItems))
            item->viewScaleChanged();
        for (MultiPointShapeItem *item : std::as_const(m_multiPointShapeItems))
            item->viewScaleChanged();
    });
}

AnnotationGraphicsView::~AnnotationGraphicsView()
{
    // The scene is a child and is deleted after this body runs. As it deletes
    // its items it emits selectionChanged for each selected one, and answering
    // that would walk item lists that already point at freed items.
    m_scene->disconnect(this);
    m_rectShapeItems.clear();
    m_multiPointShapeItems.clear();
}

void AnnotationGraphicsView::setClampToImage(bool clamp)
{
    m_clampToImage = clamp;
    const QRectF bounds = editBounds();
    for (RectShapeItem *item : std::as_const(m_rectShapeItems))
        item->setBounds(bounds);
    for (MultiPointShapeItem *item : std::as_const(m_multiPointShapeItems))
        item->setBounds(bounds);
}

QRectF AnnotationGraphicsView::editBounds() const
{
    return m_clampToImage && !m_image.isNull() ? QRectF(m_image.rect()) : QRectF();
}

QPointF AnnotationGraphicsView::clampToImage(const QPointF &scenePos) const
{
    return CanvasUtil::clamp(scenePos, editBounds());
}

namespace {

// A line of one pixel on the screen at any zoom.
QPen screenPen(const QColor &color, Qt::PenStyle style)
{
    QPen pen(color, 1, style);
    pen.setCosmetic(true);
    return pen;
}

// Brightness, contrast and gamma as one 256-entry table applied per channel.
QImage adjustedImage(const QImage &source, double brightness, double contrast, double gamma)
{
    if (source.isNull()
        || (qFuzzyIsNull(brightness) && qFuzzyIsNull(contrast) && qFuzzyCompare(gamma, 1.0))) {
        return source;
    }

    // Contrast stretches about mid-grey: up to 5x at +1, flat at -1.
    const double factor = contrast >= 0.0 ? 1.0 + 4.0 * contrast : 1.0 + contrast;
    uchar table[256];
    for (int i = 0; i < 256; ++i) {
        double v = std::pow(i / 255.0, 1.0 / std::max(gamma, 0.05));
        v = (v - 0.5) * factor + 0.5 + brightness * 0.5;
        table[i] = static_cast<uchar>(std::clamp(qRound(v * 255.0), 0, 255));
    }

    QImage out = source.convertToFormat(source.hasAlphaChannel() ? QImage::Format_ARGB32
                                                                 : QImage::Format_RGB32);
    for (int y = 0; y < out.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(out.scanLine(y));
        for (int x = 0; x < out.width(); ++x) {
            const QRgb p = line[x];
            line[x] = qRgba(table[qRed(p)], table[qGreen(p)], table[qBlue(p)], qAlpha(p));
        }
    }
    return out;
}

} // namespace

void AnnotationGraphicsView::setImage(const QImage &image)
{
    // Zoomed in, the next image of the same size is shown at the same place: someone who marks
    // small things does not have to find it anew each time.
    const bool stays = !m_autoFit && !m_image.isNull() && m_image.size() == image.size();
    m_image = image;
    m_edgesReady = false;
    applyImageAdjustment();
    m_scene->setSceneRect(image.rect());
    if (!stays)
        fitImageInView();
}

void AnnotationGraphicsView::applyImageAdjustment()
{
    m_displayedImage = adjustedImage(m_image, m_brightness, m_contrast, m_gamma);
    m_imageItem->setPixmap(QPixmap::fromImage(m_displayedImage));
}

void AnnotationGraphicsView::setImageAdjustment(double brightness, double contrast, double gamma)
{
    m_brightness = std::clamp(brightness, -1.0, 1.0);
    m_contrast = std::clamp(contrast, -1.0, 1.0);
    m_gamma = std::clamp(gamma, 0.2, 3.0);
    applyImageAdjustment();
}

QImage AnnotationGraphicsView::displayedImage() const
{
    return m_displayedImage;
}

void AnnotationGraphicsView::setFillOpacity(int percent)
{
    m_fillAlpha = std::clamp(qRound(percent * 2.55), 0, 255);
    for (RectShapeItem *item : std::as_const(m_rectShapeItems))
        item->setFillAlpha(m_fillAlpha);
    for (MultiPointShapeItem *item : std::as_const(m_multiPointShapeItems))
        item->setFillAlpha(m_fillAlpha);
}

void AnnotationGraphicsView::setColorByInstance(bool on)
{
    if (on == m_colorByInstance)
        return;
    m_colorByInstance = on;
    setShapes(m_lastShapes, m_schema);
}

QColor AnnotationGraphicsView::colorFor(const AnnoShape &shape, const LabelSchema &schema) const
{
    if (m_colorByInstance) {
        // Golden-ratio steps round the hue circle keep neighbours far apart.
        const uint key = shape.trackId() >= 0 ? uint(shape.trackId()) * 2654435761u
                                              : qHash(shape.id());
        const double hue = std::fmod((key % 10007) * 0.618033988749895, 1.0);
        return QColor::fromHsvF(hue, 0.65, 0.95);
    }
    const LabelClass *label = schema.findClass(shape.labelId());
    return label ? label->color : QColor(Qt::yellow);
}

void AnnotationGraphicsView::setCrosshairVisible(bool visible)
{
    m_crosshair = visible;
    viewport()->update();
}

void AnnotationGraphicsView::updateCrosshairStrips(const QPoint &previous, const QPoint &current)
{
    const int w = viewport()->width();
    const int h = viewport()->height();
    QRegion region;
    for (const QPoint &p : {previous, current}) {
        region += QRect(0, p.y() - 2, w, 5);
        region += QRect(p.x() - 2, 0, 5, h);
    }
    viewport()->update(region);
}

void AnnotationGraphicsView::drawForeground(QPainter *painter, const QRectF &rect)
{
    QGraphicsView::drawForeground(painter, rect);
    if (!m_crosshair || !m_cursorInViewport || m_image.isNull())
        return;

    const QRectF image(m_image.rect());
    const QPointF p = mapToScene(m_cursorViewportPos);
    if (!image.contains(p))
        return;

    painter->save();
    QPen pen(QColor(255, 255, 255, 170), 1, Qt::DashLine);
    pen.setCosmetic(true);
    painter->setPen(pen);
    painter->drawLine(QPointF(image.left(), p.y()), QPointF(image.right(), p.y()));
    painter->drawLine(QPointF(p.x(), image.top()), QPointF(p.x(), image.bottom()));
    painter->restore();
}

void AnnotationGraphicsView::resizeEvent(QResizeEvent *event)
{
    QGraphicsView::resizeEvent(event);
    if (m_autoFit) {
        fitInView(m_imageItem, Qt::KeepAspectRatio);
        emit zoomChanged(zoomFactor());
    }
}

double AnnotationGraphicsView::zoomFactor() const
{
    // The first column has the length of the scale however the view is turned.
    return std::hypot(transform().m11(), transform().m12());
}

void AnnotationGraphicsView::setViewRotation(double degrees)
{
    degrees = std::remainder(degrees, 360.0);
    if (qFuzzyCompare(degrees + 1000.0, m_viewRotation + 1000.0))
        return;
    const QPointF centre = mapToScene(viewport()->rect().center());
    const double zoom = zoomFactor();
    m_viewRotation = degrees;
    QTransform turned;
    turned.rotate(degrees);
    turned.scale(zoom, zoom);
    setTransform(turned);
    if (m_autoFit)
        fitImageInView();
    else
        centerOn(centre);
    emit zoomChanged(zoomFactor());
}

void AnnotationGraphicsView::zoomBy(double factor)
{
    zoomAround(factor, QRectF(viewport()->rect()).center());
}

void AnnotationGraphicsView::zoomAround(double factor, const QPointF &viewportPos)
{
    const double current = zoomFactor();
    if (current <= 0.0)
        return;
    const double target = std::clamp(current * factor, kMinZoom, kMaxZoom);
    if (qFuzzyCompare(target, current))
        return;

    m_autoFit = false;
    const QPointF anchor = mapToScene(viewportPos.toPoint());

    const ViewportAnchor previous = transformationAnchor();
    setTransformationAnchor(QGraphicsView::NoAnchor);
    scale(target / current, target / current);
    setTransformationAnchor(previous);

    // Scroll so the scene point that was under the pointer is under it again.
    // Near the image edges the scroll range runs out and it drifts a little,
    // which is the usual behaviour and better than letting the image float.
    const QPointF drift = QPointF(mapFromScene(anchor)) - viewportPos;
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() + qRound(drift.x()));
    verticalScrollBar()->setValue(verticalScrollBar()->value() + qRound(drift.y()));

    emit zoomChanged(target);
}

void AnnotationGraphicsView::zoomToActualSize()
{
    m_autoFit = false;
    const QPointF centre = mapToScene(viewport()->rect().center());
    setTransform(QTransform().rotate(m_viewRotation));
    centerOn(centre);
    emit zoomChanged(1.0);
}

void AnnotationGraphicsView::wheelEvent(QWheelEvent *event)
{
    const bool ctrl = event->modifiers().testFlag(Qt::ControlModifier);

    if (event->modifiers().testFlag(Qt::ShiftModifier) && (m_drawMode == DrawMode::Brush || m_drawMode == DrawMode::Eraser)) {
        const QPoint angle = event->angleDelta();
        setBrushRadius(m_brushRadius * std::pow(1.0015, angle.y() != 0 ? angle.y() : angle.x()));
        event->accept();
        return;
    }

    if (ctrl || m_wheelAction == AppSettings::WheelAction::Zoom) {
        const QPoint angle = event->angleDelta();
        const int delta = angle.y() != 0 ? angle.y() : angle.x();
        // 1.0015^120 is about 1.2 per notch; a touchpad's small deltas give a
        // smooth zoom instead of jumps.
        if (delta != 0)
            zoomAround(std::pow(1.0015, delta), event->position());
        event->accept();
        return;
    }

    if (m_wheelAction == AppSettings::WheelAction::StepFrames) {
        // Touchpads send many small deltas; a step is taken per full notch.
        m_wheelStepRemainder += event->angleDelta().y();
        while (std::abs(m_wheelStepRemainder) >= 120) {
            const int sign = m_wheelStepRemainder > 0 ? 1 : -1;
            emit frameStepRequested(-sign);   // wheel up goes back
            m_wheelStepRemainder -= sign * 120;
        }
        event->accept();
        return;
    }

    if (event->modifiers().testFlag(Qt::ShiftModifier)) {
        QScrollBar *bar = horizontalScrollBar();
        bar->setValue(bar->value() - event->angleDelta().y() / 2);
        event->accept();
        return;
    }
    QGraphicsView::wheelEvent(event);
}

void AnnotationGraphicsView::enterEvent(QEnterEvent *event)
{
    // Take keyboard focus on hover so Space, Delete and the tool keys work
    // without a click first, unless the user is typing somewhere.
    QWidget *focused = QApplication::focusWidget();
    const bool typing = qobject_cast<QLineEdit *>(focused) || qobject_cast<QAbstractSpinBox *>(focused)
                        || qobject_cast<QTextEdit *>(focused)
                        || qobject_cast<QPlainTextEdit *>(focused);
    if (!typing && window()->isActiveWindow())
        setFocus(Qt::MouseFocusReason);
    QGraphicsView::enterEvent(event);
}

void AnnotationGraphicsView::leaveEvent(QEvent *event)
{
    m_cursorInViewport = false;
    if (m_crosshair)
        updateCrosshairStrips(m_cursorViewportPos, m_cursorViewportPos);
    if (m_paintPath.isEmpty())
        hideBrushCursor();
    emit cursorLeftCanvas();
    QGraphicsView::leaveEvent(event);
}

void AnnotationGraphicsView::focusOutEvent(QFocusEvent *event)
{
    // A Space released while another widget had focus never reaches us.
    if (m_spaceHeld) {
        m_spaceHeld = false;
        if (!m_panning)
            restoreModeCursor();
    }
    QGraphicsView::focusOutEvent(event);
}

void AnnotationGraphicsView::restoreModeCursor()
{
    viewport()->setCursor(m_drawMode == DrawMode::None ? Qt::ArrowCursor : Qt::CrossCursor);
}

void AnnotationGraphicsView::reportCursor(const QPoint &viewportPos)
{
    if (m_crosshair)
        updateCrosshairStrips(m_cursorViewportPos, viewportPos);
    m_cursorViewportPos = viewportPos;
    m_cursorInViewport = true;
    const QPointF scenePos = mapToScene(viewportPos);
    const QPoint pixel(static_cast<int>(std::floor(scenePos.x())),
                       static_cast<int>(std::floor(scenePos.y())));
    const bool inside = !m_image.isNull() && m_image.rect().contains(pixel);
    emit cursorMoved(scenePos, inside, inside ? m_image.pixelColor(pixel) : QColor());
}

void AnnotationGraphicsView::clearShapeItems()
{
    // Deferred deletion, deliberately not delete. setShapes() is reached from a
    // shape item's own mouse handler — a drag commit or a visibility toggle emits
    // a signal that ends up rebuilding the scene — so deleting synchronously
    // would free both the object still executing on the stack and the sender of
    // the signal that got us here. The items are pulled out of the scene
    // immediately; only the destruction waits for the event loop.
    for (RectShapeItem *item : m_rectShapeItems) {
        m_scene->removeItem(item);
        item->deleteLater();
    }
    m_rectShapeItems.clear();

    for (MultiPointShapeItem *item : m_multiPointShapeItems) {
        m_scene->removeItem(item);
        item->deleteLater();
    }
    m_multiPointShapeItems.clear();
}

void AnnotationGraphicsView::setShapes(const QVector<AnnoShape> &shapes, const LabelSchema &schema)
{
    m_schema = schema;
    m_lastShapes = shapes;

    // Items are matched to shapes by id and updated in place, so an edit costs
    // one item rather than a rebuild of the frame, and selection, hover and a
    // drag in progress all survive it. Only shapes that appeared or vanished
    // create or delete items. Items without an id cannot be matched and are
    // always replaced.
    QHash<QString, RectShapeItem *> oldRects;
    QHash<QString, MultiPointShapeItem *> oldMulti;
    QVector<RectShapeItem *> staleRects;
    QVector<MultiPointShapeItem *> staleMulti;
    for (RectShapeItem *item : std::as_const(m_rectShapeItems)) {
        if (item->shapeId().isEmpty() || oldRects.contains(item->shapeId()))
            staleRects.append(item);
        else
            oldRects.insert(item->shapeId(), item);
    }
    for (MultiPointShapeItem *item : std::as_const(m_multiPointShapeItems)) {
        if (item->shapeId().isEmpty() || oldMulti.contains(item->shapeId()))
            staleMulti.append(item);
        else
            oldMulti.insert(item->shapeId(), item);
    }

    QVector<RectShapeItem *> rects;
    QVector<MultiPointShapeItem *> multis;

    for (int i = 0; i < shapes.size(); ++i) {
        const AnnoShape &shape = shapes.at(i);
        const QColor color = colorFor(shape, schema);

        const bool interpolated = shape.source() == ShapeSource::Interpolated;
        const bool partlyHidden = shape.attributes().value(QLatin1String(kOccludedAttribute)).toBool();
        // Within half a step, so that none gets under the image or over what is being drawn.
        const double height = std::clamp(shape.order(), -1000, 1000) / 2001.0;

        if (shape.isBoxLike()) {
            RectShapeItem *item = shape.id().isEmpty() ? nullptr : oldRects.take(shape.id());
            if (item) {
                item->setFillAlpha(m_fillAlpha);
                item->applyShape(shape.rect(), shape.rotation(), color, interpolated);
            } else {
                item = new RectShapeItem(shape.rect(), i, color, interpolated, shape.rotation());
                item->setFillAlpha(m_fillAlpha);
                item->setShapeId(shape.id());
                connect(item, &RectShapeItem::geometryChanged, this, &AnnotationGraphicsView::shapeGeometryChanged);
                connect(item, &RectShapeItem::rotationChanged, this, &AnnotationGraphicsView::shapeRotationChanged);
                m_scene->addItem(item);
                item->viewScaleChanged();
            }
            item->setShapeIndex(i);
            item->setEllipse(shape.type() == ShapeType::Ellipse);
            item->setPartlyHidden(partlyHidden);
            item->setZValue(height);
            item->setBounds(editBounds());
            item->setLocked(shape.isLocked());
            item->setLabelVisible(m_showShapeLabels);
            item->setLabelText(labelTextForShape(shape, schema));
            rects.append(item);
            continue;
        }

        MultiPointShapeItem::Config config;
        config.type = shape.type();
        config.closed = shape.type() == ShapeType::Polygon;
        config.bounds = editBounds();
        config.interpolated = interpolated;
        config.labelText = labelTextForShape(shape, schema);
        config.showLabel = m_showShapeLabels;
        config.curve = shape.curve();
        config.partlyHidden = partlyHidden;
        if (shape.type() == ShapeType::Skeleton) {
            // Edges and names come from the class's own template, so projects
            // with non-COCO skeletons draw correctly.
            const KeypointTemplate tmpl = schema.templateForClass(shape.labelId());
            config.edges = tmpl.edges;
            config.pointNames = tmpl.pointNames;
            config.showPointNames = m_showPointNames;
        }

        MultiPointShapeItem *item = shape.id().isEmpty() ? nullptr : oldMulti.take(shape.id());
        if (item && item->shapeType() != shape.type()) {
            staleMulti.append(item);
            item = nullptr;
        }
        if (item) {
            item->applyShape(shape.points(), shape.visibilityFlags(), color, config);
        } else {
            item = new MultiPointShapeItem(shape.points(), shape.visibilityFlags(), i, color, config);
            item->setShapeId(shape.id());
            connect(item, &MultiPointShapeItem::geometryChanged,
                    this, &AnnotationGraphicsView::multiPointShapeGeometryChanged);
            connect(item, &MultiPointShapeItem::curveChanged, this, &AnnotationGraphicsView::curveChanged);
            connect(item, &MultiPointShapeItem::visibilityChanged,
                    this, &AnnotationGraphicsView::shapeVisibilityChanged);
            m_scene->addItem(item);
            item->viewScaleChanged();
        }
        item->setShapeIndex(i);
        item->setZValue(height);
        item->setLocked(shape.isLocked());
        item->setFillAlpha(m_fillAlpha);
        multis.append(item);
    }

    // Whatever was not matched is gone from the frame.
    for (RectShapeItem *item : std::as_const(oldRects))
        staleRects.append(item);
    for (MultiPointShapeItem *item : std::as_const(oldMulti))
        staleMulti.append(item);
    m_rectShapeItems = staleRects;
    m_multiPointShapeItems = staleMulti;
    clearShapeItems();

    m_rectShapeItems = rects;
    m_multiPointShapeItems = multis;
    applyDisplayOptions();
}

void AnnotationGraphicsView::setLinks(const QVector<LinkLine> &links)
{
    m_links = links;
    rebuildLinkItems();
}

void AnnotationGraphicsView::rebuildLinkItems()
{
    for (QGraphicsItem *item : std::as_const(m_linkItems)) {
        m_scene->removeItem(item);
        delete item;
    }
    m_linkItems.clear();
    for (const LinkLine &link : std::as_const(m_links)) {
        if (link.from < 0 || link.to < 0 || link.from >= m_lastShapes.size() || link.to >= m_lastShapes.size()
            || !isShapeShown(link.from) || !isShapeShown(link.to))
            continue;
        const QPointF a = m_lastShapes.at(link.from).boundingRect().center();
        const QPointF b = m_lastShapes.at(link.to).boundingRect().center();
        const QPointF way = b - a;
        const double length = std::hypot(way.x(), way.y());
        if (length < 1.0)
            continue;
        QPainterPath path(a);
        path.lineTo(b);
        // The tip in the size of the image: it only has to say which way.
        const QPointF along = way / length;
        const QPointF across(-along.y(), along.x());
        const double tip = std::min(length / 4.0, std::max(6.0, m_image.width() / 90.0));
        path.moveTo(b - along * tip + across * tip * 0.5);
        path.lineTo(b);
        path.lineTo(b - along * tip - across * tip * 0.5);
        auto *arrow = new QGraphicsPathItem(path);
        QPen pen(QColor(255, 255, 255, 220), 1.8);
        pen.setCosmetic(true);
        arrow->setPen(pen);
        arrow->setZValue(0.8);
        arrow->setAcceptedMouseButtons(Qt::NoButton);
        m_scene->addItem(arrow);
        m_linkItems.append(arrow);
        auto *text = new QGraphicsSimpleTextItem(link.name);
        text->setBrush(Qt::white);
        text->setFlag(QGraphicsItem::ItemIgnoresTransformations, true);
        text->setPos((a + b) / 2.0);
        text->setZValue(0.9);
        text->setAcceptedMouseButtons(Qt::NoButton);
        m_scene->addItem(text);
        m_linkItems.append(text);
    }
}

QString AnnotationGraphicsView::labelTextForShape(const AnnoShape &shape,
                                                  const LabelSchema &schema) const
{
    const LabelClass *label = schema.findClass(shape.labelId());
    QString caption = label ? label->name : QStringLiteral("unlabelled");
    if (shape.trackId() >= 0)
        caption = QStringLiteral("%1 #%2").arg(caption).arg(shape.trackId());
    if (!shape.text().isEmpty()) {
        QString text = shape.text().text.simplified();
        if (text.size() > 28)
            text = text.left(27) + QChar(0x2026);
        caption += QStringLiteral(" “%1”").arg(text);
    }
    return caption;
}

void AnnotationGraphicsView::setShowShapeLabels(bool show)
{
    m_showShapeLabels = show;
    applyDisplayOptions();
}

void AnnotationGraphicsView::setShapesVisible(bool visible)
{
    m_shapesVisible = visible;
    applyDisplayOptions();
}

void AnnotationGraphicsView::setHiddenShapeIndices(const QSet<int> &shapeIndices)
{
    m_hiddenShapeIndices = shapeIndices;
    applyDisplayOptions();
}

void AnnotationGraphicsView::applyDisplayOptions()
{
    for (RectShapeItem *item : m_rectShapeItems) {
        item->setLabelVisible(m_showShapeLabels);
        const bool visible = m_shapesVisible && !m_hiddenShapeIndices.contains(item->shapeIndex());
        if (!visible)
            item->setSelected(false);
        item->setVisible(visible);
    }
    for (MultiPointShapeItem *item : m_multiPointShapeItems) {
        item->setLabelVisible(m_showShapeLabels);
        const bool visible = m_shapesVisible && !m_hiddenShapeIndices.contains(item->shapeIndex());
        if (!visible)
            item->setSelected(false);
        item->setVisible(visible);
    }
    rebuildLinkItems();
}

void AnnotationGraphicsView::clearPredictionItems()
{
    // Plain delete is safe here, unlike in clearShapeItems(): these items are
    // not QObjects and take no mouse input, so no rebuild can be reached from
    // inside one of their own handlers.
    for (QGraphicsItem *item : m_predictionItems) {
        m_scene->removeItem(item);
        delete item;
    }
    m_predictionItems.clear();
}

void AnnotationGraphicsView::setPredictions(const QVector<Prediction> &predictions,
                                            const LabelSchema &schema)
{
    m_predictions = predictions;
    m_schema = schema;
    rebuildPredictionItems();
}

void AnnotationGraphicsView::clearPredictions()
{
    m_predictions.clear();
    m_highlightedPredictionId.clear();
    clearPredictionItems();
}

void AnnotationGraphicsView::setHighlightedPrediction(const QString &predictionId)
{
    if (m_highlightedPredictionId == predictionId)
        return;
    m_highlightedPredictionId = predictionId;
    rebuildPredictionItems();
}

void AnnotationGraphicsView::rebuildPredictionItems()
{
    clearPredictionItems();

    for (const Prediction &prediction : m_predictions) {
        // Colour by the class the prediction would become, so a proposal that
        // maps onto an existing class already looks like it belongs.
        const LabelClass *label = m_schema.findClassByName(prediction.modelClassName);
        const QColor base = label ? label->color : QColor(0xff, 0xa5, 0x00);
        const bool highlighted = !m_highlightedPredictionId.isEmpty()
                                 && prediction.id == m_highlightedPredictionId;

        QPainterPath path;
        if (prediction.hasPolygon()) {
            path.moveTo(prediction.points.first());
            for (int i = 1; i < prediction.points.size(); ++i)
                path.lineTo(prediction.points.at(i));
            path.closeSubpath();
        } else if (prediction.isSkeleton()) {
            const KeypointTemplate skeleton = label ? m_schema.templateForClass(label->id) : KeypointTemplate();
            const auto there = [&prediction](int i) { return prediction.visibility.value(i, 2) != int(PointVisibility::NotLabeled); };
            if (skeleton.pointCount() == prediction.points.size()) {
                for (const auto &[from, to] : skeleton.edges) {
                    if (from >= 0 && to >= 0 && from < prediction.points.size() && to < prediction.points.size() && there(from) && there(to)) {
                        path.moveTo(prediction.points.at(from));
                        path.lineTo(prediction.points.at(to));
                    }
                }
            }
            const double size = std::max(2.0, std::max(prediction.box.width(), prediction.box.height()) / 60.0);
            for (int i = 0; i < prediction.points.size(); ++i) {
                if (there(i))
                    path.addEllipse(prediction.points.at(i), size, size);
            }
        } else if (const QVector<QPointF> corners = prediction.turnedCorners(); corners.size() == 4) {
            path.addPolygon(QPolygonF(corners));
            path.closeSubpath();
        } else {
            path.addRect(prediction.box);
        }

        QPen pen(base, highlighted ? 3.0 : 1.6);
        pen.setStyle(highlighted ? Qt::SolidLine : Qt::DashLine);
        pen.setCosmetic(true);   // constant on-screen width at any zoom

        QColor fill = base;
        fill.setAlpha(highlighted ? 70 : 36);

        auto *pathItem = new QGraphicsPathItem(path);
        pathItem->setPen(pen);
        if (!prediction.isSkeleton())   // its lines enclose nothing
            pathItem->setBrush(fill);
        // Below annotations, and transparent to the mouse so drawing a new shape
        // over a prediction still works.
        pathItem->setZValue(-0.8);
        pathItem->setAcceptedMouseButtons(Qt::NoButton);
        m_scene->addItem(pathItem);
        m_predictionItems.append(pathItem);

        auto *text = new QGraphicsSimpleTextItem(
            QStringLiteral("%1 %2")
                .arg(prediction.modelClassName.isEmpty() ? QStringLiteral("?")
                                                         : prediction.modelClassName)
                .arg(prediction.score, 0, 'f', 2));
        text->setBrush(base);
        // Ignore transformations so the caption stays readable when zoomed out;
        // otherwise it shrinks into an unreadable smear on a 4K frame.
        text->setFlag(QGraphicsItem::ItemIgnoresTransformations, true);
        text->setPos(prediction.box.topLeft() - QPointF(0, 2));
        text->setZValue(-0.7);
        text->setAcceptedMouseButtons(Qt::NoButton);
        m_scene->addItem(text);
        m_predictionItems.append(text);
    }
}

void AnnotationGraphicsView::setShowPointNames(bool show)
{
    m_showPointNames = show;
    for (MultiPointShapeItem *item : m_multiPointShapeItems)
        item->setShowPointNames(show);
}

void AnnotationGraphicsView::fitImageInView()
{
    m_autoFit = true;
    if (!m_imageItem->pixmap().isNull()) {
        fitInView(m_imageItem, Qt::KeepAspectRatio);
        emit zoomChanged(zoomFactor());
    }
}

bool AnnotationGraphicsView::cancelDrawing()
{
    const bool any = m_rubberBand || !m_pendingPoints.isEmpty() || !m_paintPath.isEmpty();
    dropRubberBand();
    cancelPendingShape();
    cancelPaint();   // also the ellipse in the rubber band
    m_samPressed = false;
    return any;
}

void AnnotationGraphicsView::dropRubberBand()
{
    if (!m_rubberBand)
        return;
    m_scene->removeItem(m_rubberBand);
    delete m_rubberBand;
    m_rubberBand = nullptr;
}

void AnnotationGraphicsView::setDrawMode(DrawMode mode)
{
    cancelDrawing();

    // Leaving SAM mode throws away the half-built prompt: it means nothing to
    // any other tool, and leaving the markers on screen would be misleading.
    if (m_drawMode == DrawMode::Sam && mode != DrawMode::Sam)
        clearSamPrompt();
    hideBrushCursor();

    m_drawMode = mode;
    setDragMode(mode == DrawMode::None ? QGraphicsView::RubberBandDrag : QGraphicsView::NoDrag);
    if (!m_panning && !m_spaceHeld)
        restoreModeCursor();
}

bool AnnotationGraphicsView::isDrag(const QRectF &imageRect, double screenPixels) const
{
    // On the screen, where the hand is: in pixels of the image a click on a large photo that is
    // zoomed out would be one, and a small object that is zoomed in would not.
    const double least = std::max(1.0, screenPixels / std::max(zoomFactor(), 1e-6));
    return imageRect.width() > least && imageRect.height() > least;
}

QRectF AnnotationGraphicsView::rubberBandRect(const QPointF &start, const QPointF &current) const
{
    QRectF rect(start, clampToImage(current));
    if (m_drawMode == DrawMode::Square
        || (m_drawMode == DrawMode::Ellipse && QGuiApplication::keyboardModifiers().testFlag(Qt::ShiftModifier))) {
        qreal side = qMax(qAbs(rect.width()), qAbs(rect.height()));
        // The shorter side grows to the longer one, but not over the edge of the image.
        const QRectF bounds = editBounds();
        if (!bounds.isEmpty()) {
            side = qMin(side, qMin(rect.width() < 0 ? start.x() - bounds.left() : bounds.right() - start.x(),
                                   rect.height() < 0 ? start.y() - bounds.top() : bounds.bottom() - start.y()));
        }
        rect.setWidth(rect.width() < 0 ? -side : side);
        rect.setHeight(rect.height() < 0 ? -side : side);
    }
    return rect.normalized();
}

// ---------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------

void AnnotationGraphicsView::setBrushRadius(double radius)
{
    const double wanted = std::clamp(radius, 0.5, 500.0);
    if (qFuzzyCompare(wanted, m_brushRadius))
        return;
    m_brushRadius = wanted;
    if (m_brushCursor)
        m_brushCursor->setRect(-wanted, -wanted, 2.0 * wanted, 2.0 * wanted);
    emit brushRadiusChanged(wanted);
}

void AnnotationGraphicsView::placeBrushCursor(const QPoint &viewportPos)
{
    if (m_drawMode != DrawMode::Brush && m_drawMode != DrawMode::Eraser)
        return;
    if (!m_brushCursor) {
        const QRectF circle(-m_brushRadius, -m_brushRadius, 2.0 * m_brushRadius, 2.0 * m_brushRadius);
        m_brushCursor = new QGraphicsEllipseItem(circle);
        // White dashes on black, to be seen on any image.
        QPen dark(QColor(0, 0, 0, 170), 1.6);
        dark.setCosmetic(true);
        m_brushCursor->setPen(dark);
        m_brushCursor->setZValue(3.0);
        m_brushCursor->setAcceptedMouseButtons(Qt::NoButton);
        m_scene->addItem(m_brushCursor);
    }
    m_brushCursor->setPos(mapToScene(viewportPos));
    m_brushCursor->setVisible(true);
}

void AnnotationGraphicsView::hideBrushCursor()
{
    if (!m_brushCursor)
        return;
    m_scene->removeItem(m_brushCursor);
    delete m_brushCursor;
    m_brushCursor = nullptr;
}

bool AnnotationGraphicsView::handlePaintPress(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton && event->button() != Qt::RightButton)
        return false;
    if (!m_paintPath.isEmpty())
        return true;   // the other button in the middle of a stroke
    if (event->modifiers().testFlag(Qt::ControlModifier)) {
        // Which outline to go on with, without a change of tools.
        const QList<QGraphicsItem *> under = items(event->pos());
        m_scene->clearSelection();
        for (QGraphicsItem *item : under) {
            QGraphicsItem *shape = item;
            while (shape && !shape->flags().testFlag(QGraphicsItem::ItemIsSelectable))
                shape = shape->parentItem();
            if (shape) {
                shape->setSelected(true);
                break;
            }
        }
        return true;
    }
    const bool other = event->button() == Qt::RightButton || event->modifiers().testFlag(Qt::AltModifier);
    m_paintErases = (m_drawMode == DrawMode::Eraser) != other;
    m_paintPressPos = event->pos();
    m_paintPath = {mapToScene(event->pos())};
    if (m_drawMode == DrawMode::Wand)
        pickRegion(kWandTolerance);
    showPaint();
    return true;
}

void AnnotationGraphicsView::pickRegion(int tolerance)
{
    const QPointF at = m_paintPath.first();
    m_pickedRegion = MaskPaint::alike(m_image, QPoint(int(std::floor(at.x())), int(std::floor(at.y()))), tolerance);
}

void AnnotationGraphicsView::movePaint(const QPoint &viewportPos)
{
    if (m_drawMode == DrawMode::Wand) {
        // Pulled to the right it takes in more, to the left less.
        pickRegion(std::clamp(kWandTolerance + (viewportPos.x() - m_paintPressPos.x()) / 3, 1, 200));
    } else {
        const QPointF point = mapToScene(viewportPos);
        const QPointF step = point - m_paintPath.last();
        if (std::hypot(step.x(), step.y()) < std::max(0.4, m_brushRadius / 10.0))
            return;
        m_paintPath.append(point);
    }
    showPaint();
}

void AnnotationGraphicsView::showPaint()
{
    if (!m_paintItem) {
        m_paintItem = new QGraphicsPathItem;
        m_paintItem->setZValue(2.0);
        m_paintItem->setAcceptedMouseButtons(Qt::NoButton);
        m_scene->addItem(m_paintItem);
    }
    const LabelClass *label = m_schema.findClass(m_activeLabelId);
    QColor colour = m_paintErases ? QColor(20, 20, 20) : label ? label->color : QColor(0x4f, 0xc3, 0xf7);
    colour.setAlpha(m_paintErases ? 150 : 130);
    QPainterPath path;
    if (m_drawMode == DrawMode::Wand) {
        for (const QVector<QPointF> &ring : std::as_const(m_pickedRegion))
            path.addPolygon(QPolygonF(ring));
        QPen edge(m_paintErases ? QColor(Qt::black) : colour.lighter(), 1.5);
        edge.setCosmetic(true);
        m_paintItem->setPen(edge);
        m_paintItem->setBrush(colour);
    } else {
        path.moveTo(m_paintPath.first());
        for (int i = 1; i < m_paintPath.size(); ++i)
            path.lineTo(m_paintPath.at(i));
        if (m_paintPath.size() == 1)
            path.lineTo(m_paintPath.first() + QPointF(0.01, 0.0));   // a point has no line to draw
        m_paintItem->setPen(QPen(colour, 2.0 * m_brushRadius, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        m_paintItem->setBrush(Qt::NoBrush);
    }
    m_paintItem->setPath(path);
}

bool AnnotationGraphicsView::finishPaint()
{
    if (m_paintPath.isEmpty())
        return false;
    // Emptied before anybody is told: what they do comes back here.
    const QVector<QPointF> path = m_paintPath;
    const QVector<QVector<QPointF>> region = m_pickedRegion;
    const bool erases = m_paintErases;
    cancelPaint();
    if (m_drawMode == DrawMode::Wand) {
        if (!region.isEmpty())
            emit regionPicked(region, erases, path.first());
    } else {
        emit strokePainted(path, m_brushRadius, erases);
    }
    return true;
}

void AnnotationGraphicsView::cancelPaint()
{
    m_paintPath.clear();
    m_pickedRegion.clear();
    if (m_paintItem) {
        m_scene->removeItem(m_paintItem);
        delete m_paintItem;
        m_paintItem = nullptr;
    }
}

// ---------------------------------------------------------------------------
// SAM prompting
//
// Three gestures share the mouse: a click adds an include point, Shift+click or
// right-click adds an exclude point, and a drag draws a box. Click and drag are
// only distinguishable on release, so a press records where it started and the
// decision is made there.
// ---------------------------------------------------------------------------

bool AnnotationGraphicsView::handleSamPress(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton && event->button() != Qt::RightButton)
        return false;

    m_samPressPos = mapToScene(event->pos());
    m_samPressWasNegative = event->button() == Qt::RightButton
                            || event->modifiers().testFlag(Qt::ShiftModifier);
    m_samDragging = false;
    m_samPressed = true;
    dropRubberBand();

    // Only a plain left press can grow into a box; the exclude gesture is always
    // a point, so there is nothing to rubber-band.
    if (event->button() == Qt::LeftButton && !m_samPressWasNegative) {
        m_rubberBandStart = m_samPressPos;
        m_rubberBand = new QGraphicsRectItem(QRectF(m_rubberBandStart, QSizeF(0, 0)));
        m_rubberBand->setPen(screenPen(QColor(0x4f, 0xc3, 0xf7), Qt::DashLine));
        m_scene->addItem(m_rubberBand);
    }
    return true;
}

bool AnnotationGraphicsView::handleSamRelease(QMouseEvent *event)
{
    const QRectF dragged = m_rubberBand ? m_rubberBand->rect() : QRectF();
    dropRubberBand();
    // The end of a double-click that took the mask over, or of a drag that Esc has cancelled.
    if (!std::exchange(m_samPressed, false))
        return true;

    const QPointF releasePos = mapToScene(event->pos());

    // A few pixels of travel is a click with a shaky hand, not a box.
    const bool isBox = isDrag(dragged, 6.0);

    if (isBox) {
        m_samBox = dragged;
    } else if (m_samPressWasNegative) {
        m_samNegative.append(releasePos);
    } else {
        m_samPositive.append(releasePos);
    }

    m_samDragging = false;
    rebuildSamItems();
    emitSamPrompt();
    return true;
}

void AnnotationGraphicsView::emitSamPrompt()
{
    emit samPromptChanged(m_samPositive, m_samNegative, m_samBox);
}

bool AnnotationGraphicsView::hasSamPrompt() const
{
    return !m_samPositive.isEmpty() || !m_samNegative.isEmpty() || m_samBox.isValid();
}

void AnnotationGraphicsView::setSamPreview(const QVector<QPointF> &polygon)
{
    m_samPreview = polygon;
    rebuildSamItems();
}

void AnnotationGraphicsView::clearSamPrompt()
{
    m_samPositive.clear();
    m_samNegative.clear();
    m_samBox = QRectF();
    m_samPreview.clear();
    clearSamItems();
}

void AnnotationGraphicsView::clearSamItems()
{
    for (QGraphicsItem *item : m_samItems) {
        m_scene->removeItem(item);
        delete item;
    }
    m_samItems.clear();
}

void AnnotationGraphicsView::rebuildSamItems()
{
    clearSamItems();

    // The mask preview, drawn first so the prompt markers sit on top of it.
    if (m_samPreview.size() >= 3) {
        QPainterPath path(m_samPreview.first());
        for (int i = 1; i < m_samPreview.size(); ++i)
            path.lineTo(m_samPreview.at(i));
        path.closeSubpath();

        auto *item = new QGraphicsPathItem(path);
        QPen pen(QColor(0x4f, 0xc3, 0xf7), 2.0);
        pen.setCosmetic(true);
        item->setPen(pen);
        item->setBrush(QColor(0x4f, 0xc3, 0xf7, 80));
        item->setZValue(1.0);
        item->setAcceptedMouseButtons(Qt::NoButton);
        m_scene->addItem(item);
        m_samItems.append(item);
    }

    if (m_samBox.isValid()) {
        auto *item = new QGraphicsRectItem(m_samBox);
        QPen pen(QColor(0xff, 0xd5, 0x4f), 1.5, Qt::DashLine);
        pen.setCosmetic(true);
        item->setPen(pen);
        item->setBrush(Qt::NoBrush);
        item->setZValue(1.1);
        item->setAcceptedMouseButtons(Qt::NoButton);
        m_scene->addItem(item);
        m_samItems.append(item);
    }

    // Prompt markers ignore the view transform, so they stay a usable size when
    // zoomed out on a large frame instead of vanishing.
    const auto addMarker = [this](const QPointF &point, const QColor &fill) {
        constexpr qreal radius = 4.0;
        auto *dot = new QGraphicsEllipseItem(-radius, -radius, radius * 2, radius * 2);
        dot->setBrush(fill);
        dot->setPen(QPen(Qt::white, 1.5));
        dot->setFlag(QGraphicsItem::ItemIgnoresTransformations, true);
        dot->setPos(point);
        dot->setZValue(1.2);
        dot->setAcceptedMouseButtons(Qt::NoButton);
        m_scene->addItem(dot);
        m_samItems.append(dot);
    };

    for (const QPointF &point : m_samPositive)
        addMarker(point, QColor(0x4c, 0xaf, 0x50));
    for (const QPointF &point : m_samNegative)
        addMarker(point, QColor(0xe5, 0x39, 0x35));
}

void AnnotationGraphicsView::mousePressEvent(QMouseEvent *event)
{
    m_spaceOnly = false;    // it was held to pan
    // Panning comes first, whatever the tool: middle-drag, or left-drag with
    // Space held.
    if (event->button() == Qt::MiddleButton
        || (event->button() == Qt::LeftButton && m_spaceHeld)) {
        m_panning = true;
        m_panLast = event->pos();
        viewport()->setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }

    if (m_onlyWatching) {
        event->accept();
        emit touchedWhileWatching();
        return;
    }
    // A click on something new that tracking has seen takes it.
    if (m_clickTakesPredictions && event->button() == Qt::LeftButton) {
        const QPointF at = mapToScene(event->pos());
        for (const Prediction &one : std::as_const(m_predictions)) {
            if (one.box.contains(at)) {
                event->accept();
                emit predictionClicked(one.id);
                return;
            }
        }
    }

    if (m_drawMode == DrawMode::Sam) {
        if (handleSamPress(event))
            return;
    }
    if (isPainting() && handlePaintPress(event))
        return;

    if (event->button() == Qt::LeftButton) {
        switch (m_drawMode) {
        case DrawMode::Rect:
        case DrawMode::Square:
        case DrawMode::Ellipse:
            dropRubberBand();
            m_rubberBandStart = clampToImage(mapToScene(event->pos()));
            m_rubberBand = new QGraphicsRectItem(QRectF(m_rubberBandStart, QSizeF(0, 0)));
            m_rubberBand->setPen(screenPen(Qt::yellow, Qt::DashLine));
            m_scene->addItem(m_rubberBand);
            return;
        case DrawMode::Polygon:
        case DrawMode::Polyline:
        case DrawMode::Scissors:
        case DrawMode::CutLine: {
            // Clicking the first point again closes a polygon, the way most
            // editors do; Enter and double-click still work too.
            if ((m_drawMode == DrawMode::Polygon || m_drawMode == DrawMode::Scissors) && m_pendingPoints.size() >= 3) {
                const QPointF first = mapFromScene(m_pendingPoints.first());
                if (std::hypot(first.x() - event->pos().x(), first.y() - event->pos().y()) <= 8.0) {
                    if (m_drawMode == DrawMode::Scissors) {
                        // The last piece follows the edge as well; its end is the first point.
                        m_pendingPoints += wayTo(m_pendingPoints.first());
                        m_pendingPoints.removeLast();
                    }
                    finishPendingShape();
                    return;
                }
            }
            addPendingPoint(clampToImage(mapToScene(event->pos())));
            const QPointF point = m_pendingPoints.last();
            m_pullingPoint = m_drawMode == DrawMode::Polygon || m_drawMode == DrawMode::Polyline;
            if (!m_pendingStartMarker) {
                m_pendingStartMarker = new QGraphicsEllipseItem(-5, -5, 10, 10);
                m_pendingStartMarker->setPen(QPen(Qt::yellow, 1.5));
                m_pendingStartMarker->setBrush(Qt::NoBrush);
                m_pendingStartMarker->setFlag(QGraphicsItem::ItemIgnoresTransformations, true);
                m_pendingStartMarker->setAcceptedMouseButtons(Qt::NoButton);
                m_pendingStartMarker->setPos(m_pendingPoints.first());
                m_scene->addItem(m_pendingStartMarker);
            }
            updatePendingPathItem(point);
            return;
        }
        case DrawMode::Keypoint:
            emit multiPointShapeDrawn(ShapeType::Keypoint,
                                      {clampToImage(mapToScene(event->pos()))});
            return;
        case DrawMode::Skeleton: {
            const KeypointTemplate tmpl = m_schema.templateForClass(m_activeLabelId);
            QVector<QPointF> points = tmpl.layoutAt(clampToImage(mapToScene(event->pos())));
            for (QPointF &point : points)
                point = clampToImage(point);
            emit multiPointShapeDrawn(ShapeType::Skeleton, points);
            return;
        }
        case DrawMode::Sam:
        case DrawMode::Brush:
        case DrawMode::Eraser:
        case DrawMode::Wand:
        case DrawMode::None:
            break;
        }
    }
    QGraphicsView::mousePressEvent(event);
}

void AnnotationGraphicsView::mouseMoveEvent(QMouseEvent *event)
{
    reportCursor(event->pos());

    if (m_panning) {
        const QPoint delta = event->pos() - m_panLast;
        m_panLast = event->pos();
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
        event->accept();
        return;
    }

    if (isPainting()) {
        placeBrushCursor(event->pos());
        if (!m_paintPath.isEmpty())
            movePaint(event->pos());
        event->accept();
        return;
    }

    if (m_rubberBand) {
        m_rubberBand->setRect(rubberBandRect(m_rubberBandStart, mapToScene(event->pos())));
        if (m_drawMode == DrawMode::Sam)
            m_samDragging = true;
        if (m_drawMode == DrawMode::Ellipse) {
            if (!m_paintItem) {
                m_paintItem = new QGraphicsPathItem;
                QPen pen(Qt::yellow, 1.0);
                pen.setCosmetic(true);
                m_paintItem->setPen(pen);
                m_scene->addItem(m_paintItem);
            }
            QPainterPath path;
            path.addEllipse(m_rubberBand->rect());
            m_paintItem->setPath(path);
        }
        return;
    }
    if (!m_pendingPoints.isEmpty()) {
        const QPointF pos = clampToImage(mapToScene(event->pos()));
        if (m_pullingPoint) {
            // Pulled while the button is down, the point gets a curve through it.
            const QPointF pull = pos - m_pendingPoints.last();
            if (std::hypot(pull.x(), pull.y()) * zoomFactor() > 5.0 || !m_pendingCurve.isEmpty()) {
                m_pendingCurve.resize(2 * m_pendingPoints.size());
                m_pendingCurve[m_pendingCurve.size() - 1] = pull;
                m_pendingCurve[m_pendingCurve.size() - 2] = -pull;
            }
        }
        updatePendingPathItem(pos);
        return;
    }
    // While a drawing tool is active a click draws, so shapes must not offer
    // their move cursor or hover feedback as if it would grab them.
    if (m_drawMode != DrawMode::None) {
        event->accept();
        return;
    }
    QGraphicsView::mouseMoveEvent(event);
}

void AnnotationGraphicsView::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_panning
        && (event->button() == Qt::MiddleButton || event->button() == Qt::LeftButton)) {
        m_panning = false;
        if (m_spaceHeld)
            viewport()->setCursor(Qt::OpenHandCursor);
        else
            restoreModeCursor();
        event->accept();
        return;
    }

    if (m_drawMode == DrawMode::Sam) {
        if (handleSamRelease(event))
            return;
    }

    if (isPainting()) {
        finishPaint();
        event->accept();
        return;
    }
    if (m_pullingPoint && event->button() == Qt::LeftButton) {
        m_pullingPoint = false;
        event->accept();
        return;
    }

    if (m_rubberBand) {
        const QRectF finalRect = m_rubberBand->rect();
        dropRubberBand();
        cancelPaint();   // the ellipse in it

        if (isDrag(finalRect, 3.0)) {
            if (m_drawMode == DrawMode::Ellipse)
                emit ellipseDrawn(finalRect);
            else
                emit rectDrawn(finalRect);
        }
        return;
    }
    QGraphicsView::mouseReleaseEvent(event);
}

void AnnotationGraphicsView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (m_drawMode == DrawMode::None) {
        QGraphicsView::mouseDoubleClickEvent(event);
        return;
    }
    // With a drawing tool it never goes to the shapes, which would take it as one for them:
    // the one that the first half of it has just closed would get a curve or another point.
    const bool pans = event->button() == Qt::MiddleButton || m_spaceHeld;
    if (!pans && drawsOutline()) {
        if (!m_pendingPoints.isEmpty())
            finishPendingShape();
        return;
    }
    if (!pans && m_drawMode == DrawMode::Sam && m_samPreview.size() >= 3) {
        // The press half of this double-click already added a point and asked
        // for a fresh mask; committing the preview we have is what the user
        // means by double-clicking an object.
        emit samCommitRequested();
        return;
    }
    if (event->button() == Qt::LeftButton && (m_drawMode == DrawMode::Keypoint || m_drawMode == DrawMode::Skeleton))
        return;   // one, not two in the same place
    // Two dabs one after another are two dabs, and a box can begin right after a click.
    mousePressEvent(event);
}

void AnnotationGraphicsView::updatePendingPathItem(const QPointF &cursorPos)
{
    if (m_pendingPoints.isEmpty())
        return;

    if (!m_pendingPathItem) {
        m_pendingPathItem = new QGraphicsPathItem();
        m_pendingPathItem->setPen(screenPen(Qt::yellow, Qt::DashLine));
        m_scene->addItem(m_pendingPathItem);
    }

    QPainterPath path(m_pendingPoints.first());
    const auto bend = [this](int at) { return m_pendingCurve.value(at); };
    for (int i = 1; i < m_pendingPoints.size(); ++i)
        path.cubicTo(m_pendingPoints.at(i - 1) + bend(2 * i - 1), m_pendingPoints.at(i) + bend(2 * i), m_pendingPoints.at(i));
    if (m_pullingPoint && !m_pendingCurve.isEmpty()) {
        const QPointF at = m_pendingPoints.last();
        path.moveTo(at + m_pendingCurve.at(m_pendingCurve.size() - 2));
        path.lineTo(at + m_pendingCurve.last());
    } else if (!m_pullingPoint) {
        const QVector<QPointF> way = wayTo(cursorPos);
        if (way.size() == 1) {
            path.cubicTo(m_pendingPoints.last() + bend(2 * int(m_pendingPoints.size()) - 1), way.first(), way.first());
        } else {
            for (const QPointF &point : way)
                path.lineTo(point);
        }
    }
    m_pendingPathItem->setPath(path);
}

std::optional<QPointF> AnnotationGraphicsView::snapped(const QPointF &scenePos, int *shape) const
{
    if (!m_snapping)
        return std::nullopt;
    double least = 9.0 / std::max(zoomFactor(), 1e-6);
    std::optional<QPointF> place;
    for (int i = 0; i < m_lastShapes.size(); ++i) {
        const AnnoShape &one = m_lastShapes.at(i);
        if (one.type() == ShapeType::Keypoint || one.type() == ShapeType::Skeleton || !isShapeShown(i))
            continue;
        const double reach = least;
        if (!one.boundingRect().adjusted(-reach, -reach, reach, reach).contains(scenePos))
            continue;
        double away = 0.0;
        const QPointF at = ShapeEdits::nearestOn(one.outline(), one.type() != ShapeType::Polyline, scenePos, &away);
        if (away < least) {
            least = away;
            place = at;
            *shape = i;
        }
    }
    return place;
}

QVector<QPointF> AnnotationGraphicsView::wayTo(const QPointF &scenePos)
{
    if (m_pendingPoints.isEmpty())
        return {scenePos};
    if (m_drawMode == DrawMode::Scissors) {
        if (!m_edgesReady) {
            m_edges.setImage(m_displayedImage);
            m_edgesReady = true;
            m_edges.begin(m_pendingPoints.last());
        } else if (!m_edges.hasBegun()) {
            m_edges.begin(m_pendingPoints.last());
        }
        QVector<QPointF> way = m_edges.to(scenePos);
        way.removeFirst();
        return way;
    }
    int shape = -1;
    const std::optional<QPointF> place = m_drawMode == DrawMode::CutLine ? std::nullopt : snapped(scenePos, &shape);
    if (!place)
        return {scenePos};
    if (shape == m_pendingSnap && m_pendingSnap >= 0) {
        // Both ends lie on the same neighbour: its line is taken over, so no gap stays.
        const AnnoShape &neighbour = m_lastShapes.at(shape);
        QVector<QPointF> way = ShapeEdits::along(neighbour.outline(), neighbour.type() != ShapeType::Polyline, m_pendingPoints.last(), *place);
        way.removeFirst();
        return way;
    }
    return {*place};
}

void AnnotationGraphicsView::addPendingPoint(const QPointF &scenePos)
{
    m_pendingSteps.append(int(m_pendingPoints.size()));
    int shape = -1;
    if (m_pendingPoints.isEmpty()) {
        const std::optional<QPointF> place = drawsOutline() && m_drawMode != DrawMode::CutLine ? snapped(scenePos, &shape) : std::nullopt;
        m_pendingPoints.append(place.value_or(scenePos));
    } else {
        m_pendingPoints += wayTo(scenePos);
        if (m_drawMode != DrawMode::CutLine)
            snapped(scenePos, &shape);
    }
    m_pendingSnap = shape;
    if (!m_pendingCurve.isEmpty())
        m_pendingCurve.resize(2 * m_pendingPoints.size());
    if (m_drawMode == DrawMode::Scissors && m_edgesReady)
        m_edges.begin(m_pendingPoints.last());
}

void AnnotationGraphicsView::finishPendingShape()
{
    // A double-click puts its point twice.
    while (m_pendingPoints.size() > 2 && QLineF(m_pendingPoints.last(), m_pendingPoints.at(m_pendingPoints.size() - 2)).length() < 1e-6) {
        m_pendingPoints.removeLast();
        if (!m_pendingCurve.isEmpty())
            m_pendingCurve.resize(2 * m_pendingPoints.size());
    }
    // Emptied before anybody is told: what they do comes back here.
    const QVector<QPointF> points = m_pendingPoints;
    const QVector<QPointF> curve = m_pendingCurve;
    const DrawMode mode = m_drawMode;
    cancelPendingShape();
    if (points.size() < 2)
        return;
    if (mode == DrawMode::CutLine) {
        emit cutLineDrawn(points);
        return;
    }
    const ShapeType type = mode == DrawMode::Polyline ? ShapeType::Polyline : ShapeType::Polygon;
    if (curve.isEmpty())
        emit multiPointShapeDrawn(type, points);
    else
        emit curveDrawn(type, points, curve);
}

void AnnotationGraphicsView::cancelPendingShape()
{
    if (m_pendingPathItem) {
        m_scene->removeItem(m_pendingPathItem);
        delete m_pendingPathItem;
        m_pendingPathItem = nullptr;
    }
    if (m_pendingStartMarker) {
        m_scene->removeItem(m_pendingStartMarker);
        delete m_pendingStartMarker;
        m_pendingStartMarker = nullptr;
    }
    m_pendingPoints.clear();
    m_pendingSteps.clear();
    m_pendingCurve.clear();
    m_pendingSnap = -1;
    m_pullingPoint = false;
}

void AnnotationGraphicsView::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Space) {
        // Held, not toggled: the hand shows while Space is down and a drag pans.
        if (!event->isAutoRepeat()) {
            m_spaceHeld = true;
            m_spaceOnly = true;
            if (!m_panning)
                viewport()->setCursor(Qt::OpenHandCursor);
        }
        event->accept();
        return;
    }

    // What is half drawn first, whatever the tool; then the prompt, the selection, the tool.
    if (event->key() == Qt::Key_Escape && cancelDrawing())
        return;

    if (m_drawMode == DrawMode::Sam) {
        switch (event->key()) {
        case Qt::Key_Escape:
            // A first Escape drops the prompt; with none left it leaves SAM.
            if (hasSamPrompt()) {
                clearSamPrompt();
                emit samCancelled();
                return;
            }
            break;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (m_samPreview.size() >= 3)
                emit samCommitRequested();
            return;
        case Qt::Key_Backspace:
            // Undo the last thing added, newest first: box, then excludes,
            // then includes — the reverse of the order they are usually given.
            if (m_samBox.isValid())
                m_samBox = QRectF();
            else if (!m_samNegative.isEmpty())
                m_samNegative.removeLast();
            else if (!m_samPositive.isEmpty())
                m_samPositive.removeLast();
            else
                return;

            m_samPreview.clear();
            rebuildSamItems();
            emitSamPrompt();
            return;
        default:
            break;
        }
    }

    if (isPainting()) {
        switch (event->key()) {
        case Qt::Key_BracketLeft:
            setBrushRadius(m_brushRadius / 1.15);
            return;
        case Qt::Key_BracketRight:
            setBrushRadius(m_brushRadius * 1.15);
            return;
        case Qt::Key_Escape:
            // The outline that is being painted, then the tool.
            if (!m_scene->selectedItems().isEmpty()) {
                m_scene->clearSelection();
                return;
            }
            break;
        default:
            break;
        }
    }

    if (!m_pendingPoints.isEmpty()) {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            finishPendingShape();
            return;
        }
        if (event->key() == Qt::Key_Backspace) {
            // Take back the last click; with none left the shape is abandoned.
            m_pendingPoints.resize(m_pendingSteps.isEmpty() ? 0 : m_pendingSteps.takeLast());
            if (!m_pendingCurve.isEmpty())
                m_pendingCurve.resize(2 * m_pendingPoints.size());
            m_pendingSnap = -1;
            if (m_pendingPoints.isEmpty()) {
                cancelPendingShape();
                return;
            }
            if (m_drawMode == DrawMode::Scissors && m_edgesReady)
                m_edges.begin(m_pendingPoints.last());
            updatePendingPathItem(clampToImage(mapToScene(mapFromGlobal(QCursor::pos()))));
            return;
        }
    }

    if (m_clickTakesPredictions && !m_predictions.isEmpty() && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        event->accept();
        emit predictionsAnswered(true);
        return;
    }

    if (event->key() == Qt::Key_Escape) {
        m_scene->clearSelection();
        emit escapePressed();
        event->accept();
        return;
    }

    if (event->key() == Qt::Key_Delete && deleteSelection())
        return;
    // The selected shapes by one pixel, with Shift by ten.
    if (!selectedShapeIndices().isEmpty() && !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier))) {
        const double far = event->modifiers().testFlag(Qt::ShiftModifier) ? 10.0 : 1.0;
        const QPointF way = event->key() == Qt::Key_Left ? QPointF(-far, 0) : event->key() == Qt::Key_Right ? QPointF(far, 0)
                            : event->key() == Qt::Key_Up ? QPointF(0, -far) : event->key() == Qt::Key_Down ? QPointF(0, far) : QPointF();
        if (!way.isNull()) {
            event->accept();
            emit nudgeRequested(way);
            return;
        }
    }
    QGraphicsView::keyPressEvent(event);
}

bool AnnotationGraphicsView::removeActiveVertex()
{
    for (MultiPointShapeItem *item : std::as_const(m_multiPointShapeItems)) {
        if (item->isSelected() && item->activeVertex() >= 0 && item->removeActiveVertex())
            return true;
    }
    return false;
}

bool AnnotationGraphicsView::deleteSelection()
{
    // A vertex picked on the selected polygon goes first: Delete after clicking
    // a vertex means that vertex, not the whole shape.
    if (removeActiveVertex())
        return true;
    const QVector<int> indices = selectedShapeIndices();
    if (indices.isEmpty()) {
        if (!m_clickTakesPredictions || m_predictions.isEmpty())
            return false;
        emit predictionsAnswered(false);
        return true;
    }
    emit deleteRequested(indices);
    return true;
}

QVector<int> AnnotationGraphicsView::selectedShapeIndices() const
{
    QVector<int> indices;
    for (RectShapeItem *item : m_rectShapeItems) {
        if (item->isSelected())
            indices.append(item->shapeIndex());
    }
    for (MultiPointShapeItem *item : m_multiPointShapeItems) {
        if (item->isSelected())
            indices.append(item->shapeIndex());
    }
    std::sort(indices.begin(), indices.end());
    return indices;
}

void AnnotationGraphicsView::selectShapes(const QVector<int> &shapeIndices)
{
    m_scene->clearSelection();
    for (RectShapeItem *item : m_rectShapeItems)
        item->setSelected(shapeIndices.contains(item->shapeIndex()));
    for (MultiPointShapeItem *item : m_multiPointShapeItems)
        item->setSelected(shapeIndices.contains(item->shapeIndex()));
}

void AnnotationGraphicsView::ensureShapeVisible(int shapeIndex)
{
    if (shapeIndex < 0 || shapeIndex >= m_lastShapes.size())
        return;
    const QRectF box = m_lastShapes.at(shapeIndex).boundingRect();
    const double side = std::max({box.width(), box.height(), 1.0}) * zoomFactor();
    if (side < 70.0)
        zoomBy(std::min(110.0 / side, kMaxZoom / zoomFactor()));
    ensureVisible(box, 60, 60);
}

void AnnotationGraphicsView::finishDrawing()
{
    if (!m_pendingPoints.isEmpty())
        finishPendingShape();
}

void AnnotationGraphicsView::selectAllShapes()
{
    for (RectShapeItem *item : m_rectShapeItems)
        item->setSelected(item->isVisible());
    for (MultiPointShapeItem *item : m_multiPointShapeItems)
        item->setSelected(item->isVisible());
}

void AnnotationGraphicsView::keyReleaseEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Space) {
        if (!event->isAutoRepeat()) {
            const bool tapped = m_spaceHeld && m_spaceOnly;
            m_spaceHeld = false;
            if (!m_panning)
                restoreModeCursor();
            if (tapped)
                emit spaceTapped();
        }
        event->accept();
        return;
    }
    QGraphicsView::keyReleaseEvent(event);
}

int AnnotationGraphicsView::selectedShapeIndex() const
{
    for (RectShapeItem *item : m_rectShapeItems) {
        if (item->isSelected())
            return item->shapeIndex();
    }
    for (MultiPointShapeItem *item : m_multiPointShapeItems) {
        if (item->isSelected())
            return item->shapeIndex();
    }
    return -1;
}

void AnnotationGraphicsView::selectShape(int shapeIndex)
{
    m_scene->clearSelection();

    for (RectShapeItem *item : m_rectShapeItems) {
        if (item->shapeIndex() == shapeIndex) {
            item->setSelected(true);
            centerOn(item);
        }
    }
    for (MultiPointShapeItem *item : m_multiPointShapeItems) {
        if (item->shapeIndex() == shapeIndex) {
            item->setSelected(true);
            centerOn(item);
        }
    }
}
