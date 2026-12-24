#include "imagepane.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

ImagePane::ImagePane(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(false);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setToolTip(tr("Wheel: larger and smaller. Drag to move. Double-click: all of it."));
}

void ImagePane::setImage(const QImage &image, const QString &note)
{
    const bool other = image.size() != m_image.size();
    m_image = image;
    m_message = note;
    if (other || m_scale <= 0.0)
        fit();
    update();
}

void ImagePane::setMessage(const QString &text)
{
    m_image = QImage();
    m_shapes.clear();
    m_message = text;
    update();
}

void ImagePane::setShapes(const QVector<AnnoShape> &shapes, const QHash<int, QColor> &colors)
{
    m_shapes = shapes;
    m_colors = colors;
    update();
}

void ImagePane::setMarks(const QVector<QPointF> &marks)
{
    m_marks = marks;
    update();
}

double ImagePane::fitting() const
{
    if (m_image.isNull() || width() < 2 || height() < 2)
        return 1.0;
    return std::min(double(width()) / m_image.width(), double(height()) / m_image.height());
}

void ImagePane::fit()
{
    m_scale = 0.0;
    m_middle = QPointF(m_image.width() / 2.0, m_image.height() / 2.0);
    update();
    emit visibleChanged(visible());
}

QPointF ImagePane::toImage(const QPointF &at) const
{
    const double scale = m_scale > 0.0 ? m_scale : fitting();
    return m_middle + (at - QPointF(width() / 2.0, height() / 2.0)) / scale;
}

QPointF ImagePane::fromImage(const QPointF &at) const
{
    const double scale = m_scale > 0.0 ? m_scale : fitting();
    return (at - m_middle) * scale + QPointF(width() / 2.0, height() / 2.0);
}

QRectF ImagePane::visible() const
{
    if (m_image.isNull())
        return QRectF(0, 0, 1, 1);
    if (m_scale <= 0.0)
        return QRectF(0, 0, 1, 1);
    const QPointF a = toImage(QPointF(0, 0)), b = toImage(QPointF(width(), height()));
    return QRectF(QPointF(a.x() / m_image.width(), a.y() / m_image.height()), QPointF(b.x() / m_image.width(), b.y() / m_image.height()));
}

void ImagePane::show(const QRectF &wanted)
{
    if (m_image.isNull())
        return;
    if (wanted == QRectF(0, 0, 1, 1)) {
        m_scale = 0.0;
        m_middle = QPointF(m_image.width() / 2.0, m_image.height() / 2.0);
    } else {
        m_scale = std::min(width() / (wanted.width() * m_image.width()), height() / (wanted.height() * m_image.height()));
        m_middle = QPointF(wanted.center().x() * m_image.width(), wanted.center().y() * m_image.height());
    }
    update();
}

void ImagePane::keepInside()
{
    m_middle.setX(std::clamp(m_middle.x(), 0.0, double(m_image.width())));
    m_middle.setY(std::clamp(m_middle.y(), 0.0, double(m_image.height())));
}

void ImagePane::moved()
{
    keepInside();
    update();
    emit visibleChanged(visible());
}

void ImagePane::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.fillRect(rect(), palette().color(QPalette::Base));
    if (m_image.isNull()) {
        painter.setPen(palette().color(QPalette::PlaceholderText));
        painter.drawText(rect().adjusted(12, 12, -12, -12), Qt::AlignCenter | Qt::TextWordWrap, m_message);
        return;
    }
    const double scale = m_scale > 0.0 ? m_scale : fitting();
    painter.setRenderHint(QPainter::SmoothPixmapTransform, scale < 3.0);
    painter.save();
    painter.translate(width() / 2.0, height() / 2.0);
    painter.scale(scale, scale);
    painter.translate(-m_middle);
    painter.drawImage(QPointF(0, 0), m_image);
    painter.setRenderHint(QPainter::Antialiasing);
    for (const AnnoShape &shape : m_shapes) {
        QPen pen(m_colors.value(shape.labelId(), QColor(18, 165, 148)), 2);
        pen.setCosmetic(true);
        painter.setPen(pen);
        const QVector<QPointF> ring = shape.outline();
        if (ring.size() >= 3) {
            painter.drawPolygon(QPolygonF(ring));
        } else if (shape.type() == ShapeType::Polyline) {
            painter.drawPolyline(QPolygonF(shape.points()));
        } else {
            for (const QPointF &point : shape.points())
                painter.drawEllipse(point, 3.0 / scale, 3.0 / scale);
        }
    }
    painter.restore();
    painter.setRenderHint(QPainter::Antialiasing);
    for (int i = 0; i < m_marks.size(); ++i) {
        const QPointF at = fromImage(m_marks.at(i));
        painter.setPen(QPen(QColor(0, 0, 0, 160), 3));
        painter.drawEllipse(at, 9, 9);
        painter.setPen(QPen(QColor(240, 185, 90), 1.5));
        painter.drawEllipse(at, 9, 9);
        painter.drawText(QRectF(at.x() - 9, at.y() - 9, 18, 18), Qt::AlignCenter, QString::number(i + 1));
    }
    if (!m_message.isEmpty()) {
        const QRect line = QRect(0, height() - 22, width(), 22);
        painter.fillRect(line, QColor(0, 0, 0, 140));
        painter.setPen(Qt::white);
        painter.drawText(line.adjusted(6, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft, painter.fontMetrics().elidedText(m_message, Qt::ElideMiddle, width() - 12));
    }
}

void ImagePane::wheelEvent(QWheelEvent *event)
{
    if (m_image.isNull())
        return;
    const QPointF under = toImage(event->position());
    const double before = m_scale > 0.0 ? m_scale : fitting();
    const double next = std::clamp(before * std::pow(1.0015, event->angleDelta().y()), fitting() * 0.999, 60.0);
    if (next <= fitting()) {
        fit();
        return;
    }
    m_scale = next;
    // What is under the mouse stays there.
    m_middle = under - (event->position() - QPointF(width() / 2.0, height() / 2.0)) / next;
    moved();
}

void ImagePane::mousePressEvent(QMouseEvent *event)
{
    m_pressed = m_last = event->position();
    m_dragging = false;
}

void ImagePane::mouseMoveEvent(QMouseEvent *event)
{
    if (!(event->buttons() & (Qt::LeftButton | Qt::MiddleButton)) || m_image.isNull())
        return;
    m_dragging = m_dragging || (event->position() - m_pressed).manhattanLength() > 5;
    if (m_dragging && m_scale > 0.0) {
        m_middle -= (event->position() - m_last) / m_scale;
        moved();
    }
    m_last = event->position();
}

void ImagePane::mouseReleaseEvent(QMouseEvent *event)
{
    if (!m_dragging && !m_image.isNull() && event->button() == Qt::LeftButton) {
        const QPointF at = toImage(event->position());
        if (QRectF(m_image.rect()).contains(at))
            emit clicked(at);
    }
    m_dragging = false;
}

void ImagePane::mouseDoubleClickEvent(QMouseEvent *)
{
    if (!m_image.isNull())
        fit();
}

void ImagePane::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_scale > 0.0)
        emit visibleChanged(visible());
}
