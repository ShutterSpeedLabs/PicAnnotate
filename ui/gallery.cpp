#include "gallery.h"

#include "theme.h"
#include "thumbnails.h"

#include "../core/project.h"

#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>

namespace {

constexpr int kGap = 6;
constexpr int kNoteRole = Qt::UserRole + 1;

const AnnoShape *shapeByRef(const QVector<AnnoShape> &shapes, const QString &ref)
{
    for (const AnnoShape &shape : shapes) {
        if (shape.ref() == ref)
            return &shape;
    }
    return nullptr;
}

} // namespace

// ---- the model ----------------------------------------------------------------------------

GalleryModel::GalleryModel(const Project &project, QObject *parent)
    : QAbstractListModel(parent)
    , m_project(project)
{
}

void GalleryModel::setItems(const QVector<GalleryItem> &items)
{
    beginResetModel();
    m_items = items;
    endResetModel();
}

void GalleryModel::removeItems(const QVector<GalleryItem> &gone)
{
    for (int row = int(m_items.size()) - 1; row >= 0; --row) {
        if (gone.contains(m_items.at(row))) {
            beginRemoveRows({}, row, row);
            m_items.removeAt(row);
            endRemoveRows();
        }
    }
}

void GalleryModel::refresh()
{
    if (!m_items.isEmpty())
        emit dataChanged(index(0), index(int(m_items.size()) - 1));
}

int GalleryModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_items.size());
}

QVariant GalleryModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_items.size())
        return QVariant();
    const GalleryItem &item = m_items.at(index.row());
    switch (role) {
    case Qt::DisplayRole: {
        if (item.shape.isEmpty())
            return m_project.frameLabel(item.frame);
        const QVector<AnnoShape> shapes = m_project.resolvedShapes(item.frame);
        const AnnoShape *shape = shapeByRef(shapes, item.shape);
        const LabelClass *label = shape ? m_project.labelSchema().findClass(shape->labelId()) : nullptr;
        return !shape ? tr("(gone)") : label ? label->name : tr("(no class)");
    }
    case kNoteRole:
        return item.note;
    case Qt::ToolTipRole: {
        QStringList lines{m_project.frameLabel(item.frame)};
        if (!item.note.isEmpty())
            lines << item.note;
        const FrameAnnotations &stored = m_project.annotationsAt(item.frame);
        if (stored.isLeftOut())
            lines << (stored.leftOutWhy().isEmpty() ? tr("Left out") : tr("Left out: %1").arg(stored.leftOutWhy()));
        if (!stored.tags().isEmpty())
            lines << tr("Tags: %1").arg(stored.tags().join(QStringLiteral(", ")));
        return lines.join(QLatin1Char('\n'));
    }
    default:
        return QVariant();
    }
}

// ---- painting -----------------------------------------------------------------------------

class GalleryView::Delegate : public QStyledItemDelegate
{
public:
    explicit Delegate(GalleryView *view) : QStyledItemDelegate(view), m_view(view) {}

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return m_view->gridSize(); }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const GalleryItem &item = m_view->m_model->items().at(index.row());
        const Project &project = m_view->m_project;
        const QRect cell = option.rect.adjusted(kGap / 2, kGap / 2, -kGap / 2, -kGap / 2);
        const int line = option.fontMetrics.height();
        const QRect picture(cell.left(), cell.top(), cell.width(), m_view->m_size);
        const bool selected = option.state & QStyle::State_Selected;
        painter->save();
        painter->setClipRect(option.rect);
        painter->fillRect(picture, Theme::Color::base());

        const QVector<AnnoShape> shapes = item.shape.isEmpty() && !m_view->m_labels ? QVector<AnnoShape>() : project.resolvedShapes(item.frame);
        const AnnoShape *shape = item.shape.isEmpty() ? nullptr : shapeByRef(shapes, item.shape);
        QRectF part;
        if (shape)
            part = Thumbnails::shownPart(shape->boundingRect(), project.annotationsAt(item.frame).imageSize());
        const FrameAnnotations &stored = project.annotationsAt(item.frame);
        if (item.shape.isEmpty() || shape) {
            const QImage image = m_view->m_thumbnails->get(item.frame, picture.size(), part);
            if (image.width() > 1) {
                const QRect place(picture.left() + (picture.width() - image.width()) / 2, picture.top() + (picture.height() - image.height()) / 2,
                                  image.width(), image.height());
                painter->setOpacity(stored.isLeftOut() ? 0.35 : 1.0);
                painter->drawImage(place.topLeft(), image);
                painter->setOpacity(1.0);
                if (m_view->m_labels)
                    drawLabels(painter, project, item, shapes, place, part);
            } else if (image.isNull()) {
                painter->setPen(Theme::Color::border());
                painter->drawText(picture, Qt::AlignCenter, QStringLiteral("..."));
            } else {
                painter->setPen(Theme::Color::muted());
                painter->drawText(picture, Qt::AlignCenter, GalleryView::tr("cannot be read"));
            }
        }
        if (stored.isLeftOut()) {
            painter->setPen(QPen(QColor(0xdc, 0x3c, 0x3d), 2));
            painter->drawLine(picture.bottomLeft(), picture.topRight());
        }
        painter->setPen(QPen(selected ? Theme::Color::accent() : Theme::Color::border(), selected ? 3 : 1));
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(picture.adjusted(1, 1, -1, -1));

        const QString note = index.data(kNoteRole).toString();
        painter->setPen(selected ? Theme::Color::text() : Theme::Color::muted());
        const QRect text(cell.left(), picture.bottom() + 2, cell.width(), line);
        painter->drawText(text, Qt::AlignHCenter, option.fontMetrics.elidedText(index.data().toString(), Qt::ElideMiddle, text.width()));
        if (!note.isEmpty()) {
            painter->setPen(Theme::Color::text());
            painter->drawText(text.translated(0, line), Qt::AlignHCenter, option.fontMetrics.elidedText(note, Qt::ElideRight, text.width()));
        }
        painter->restore();
    }

private:
    static void drawLabels(QPainter *painter, const Project &project, const GalleryItem &item, const QVector<AnnoShape> &shapes,
                           const QRect &place, const QRectF &part)
    {
        QSizeF full(project.annotationsAt(item.frame).imageSize());
        if (full.isEmpty())
            full = project.frameSize(item.frame);
        if (full.isEmpty())
            return;
        const QRectF shown = part.isValid() ? part : QRectF(QPointF(0, 0), full);
        QTransform toPlace;
        toPlace.translate(place.left(), place.top());
        toPlace.scale(place.width() / shown.width(), place.height() / shown.height());
        toPlace.translate(-shown.left(), -shown.top());
        painter->save();
        painter->setClipRect(place);
        painter->setBrush(Qt::NoBrush);
        for (const AnnoShape &shape : shapes) {
            const bool meant = item.shape.isEmpty() || shape.ref() == item.shape;
            const LabelClass *label = project.labelSchema().findClass(shape.labelId());
            QColor color = label ? label->color : QColor(Qt::gray);
            if (!meant)
                color.setAlpha(110);
            painter->setPen(QPen(color, meant && !item.shape.isEmpty() ? 2.0 : 1.2));
            if (shape.type() == ShapeType::Rect) {
                painter->drawPolygon(toPlace.map(QPolygonF(shape.rotatedRectCorners())));
            } else if (shape.type() == ShapeType::Polygon) {
                painter->drawPolygon(toPlace.map(QPolygonF(shape.points())));
            } else if (shape.type() == ShapeType::Ellipse) {
                painter->drawPolygon(toPlace.map(QPolygonF(shape.outline())));
            } else if (shape.type() == ShapeType::Polyline) {
                painter->drawPolyline(toPlace.map(QPolygonF(shape.points())));
            } else {
                for (int i = 0; i < shape.points().size(); ++i) {
                    if (shape.visibilityAt(i) != PointVisibility::NotLabeled)
                        painter->drawEllipse(toPlace.map(shape.points().at(i)), 2.0, 2.0);
                }
            }
        }
        painter->restore();
    }

    GalleryView *m_view;
};

// ---- the view -----------------------------------------------------------------------------

GalleryView::GalleryView(const Project &project, Thumbnails *thumbnails, QWidget *parent)
    : QListView(parent)
    , m_project(project)
    , m_thumbnails(thumbnails)
    , m_model(new GalleryModel(project, this))
    , m_repaint(new QTimer(this))
{
    setModel(m_model);
    setItemDelegate(new Delegate(this));
    setViewMode(QListView::IconMode);
    setResizeMode(QListView::Adjust);
    setMovement(QListView::Static);
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setUniformItemSizes(true);
    setLayoutMode(QListView::Batched);
    setBatchSize(2000);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    verticalScrollBar()->setSingleStep(40);
    setPictureSize(m_size);
    // Pictures come in by the dozen; the grid is painted once for all of them.
    m_repaint->setSingleShot(true);
    m_repaint->setInterval(40);
    connect(m_repaint, &QTimer::timeout, viewport(), qOverload<>(&QWidget::update));
    connect(m_thumbnails, &Thumbnails::ready, m_repaint, [this] {
        if (isVisible() && !m_repaint->isActive())
            m_repaint->start();
    });
    connect(this, &QListView::clicked, this, [this](const QModelIndex &index) { emit opened(m_model->items().at(index.row())); });
    connect(this, &QListView::activated, this, [this](const QModelIndex &index) { emit opened(m_model->items().at(index.row())); });
    connect(selectionModel(), &QItemSelectionModel::selectionChanged, this, &GalleryView::chosenChanged);
    connect(m_model, &QAbstractItemModel::modelReset, this, &GalleryView::chosenChanged);
}

void GalleryView::setItems(const QVector<GalleryItem> &items)
{
    m_thumbnails->forgetWaiting();
    m_model->setItems(items);
    scrollToTop();
}

QVector<GalleryItem> GalleryView::chosen() const
{
    QVector<int> rows;
    for (const QModelIndex &index : selectionModel()->selectedIndexes())
        rows.append(index.row());
    std::sort(rows.begin(), rows.end());
    QVector<GalleryItem> items;
    for (int row : rows)
        items.append(m_model->items().at(row));
    return items;
}

void GalleryView::setPictureSize(int side)
{
    side = std::clamp(side, 60, 480);
    m_size = side;
    setGridSize(QSize(side * 5 / 4 + kGap, side + 2 * fontMetrics().height() + 6 + kGap));
    m_thumbnails->forgetWaiting();
    viewport()->update();
    emit pictureSizeChanged(side);
}

void GalleryView::setShowsLabels(bool on)
{
    m_labels = on;
    viewport()->update();
}

void GalleryView::wheelEvent(QWheelEvent *event)
{
    if (event->modifiers() & Qt::ControlModifier) {
        setPictureSize(event->angleDelta().y() > 0 ? m_size * 6 / 5 : m_size * 5 / 6);
        event->accept();
        return;
    }
    QListView::wheelEvent(event);
}
