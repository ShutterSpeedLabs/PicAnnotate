#include "scattermap.h"

#include "theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

ScatterMap::ScatterMap(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setMinimumSize(260, 220);
    setCursor(Qt::CrossCursor);
}

void ScatterMap::setPoints(const QVector<QPointF> &points)
{
    m_points = points;
    m_colors.clear();
    m_chosen.clear();
    m_hover = -1;
    showAll();
    emit chosenChanged();
}

void ScatterMap::setColors(const QVector<QColor> &colors)
{
    m_colors = colors;
    update();
}

void ScatterMap::setChosen(const QSet<int> &chosen)
{
    m_chosen = chosen;
    update();
    emit chosenChanged();
}

void ScatterMap::setPlaceholder(const QString &text)
{
    m_placeholder = text;
    update();
}

void ScatterMap::showAll()
{
    m_zoom = 1.0;
    m_middle = QPointF(0.5, 0.5);
    update();
}

QPointF ScatterMap::toWidget(const QPointF &point) const
{
    const double side = std::max(40, std::min(width(), height()) - 24) * m_zoom;
    return QPointF(width() / 2.0 + (point.x() - m_middle.x()) * side, height() / 2.0 + (point.y() - m_middle.y()) * side);
}

int ScatterMap::pointAt(const QPointF &pos) const
{
    int best = -1;
    double least = 10.0 * 10.0;
    for (int i = 0; i < m_points.size(); ++i) {
        const QPointF d = toWidget(m_points.at(i)) - pos;
        const double away = d.x() * d.x() + d.y() * d.y();
        if (away < least) {
            least = away;
            best = i;
        }
    }
    return best;
}

void ScatterMap::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), Theme::Color::base());
    if (m_points.isEmpty()) {
        p.setPen(Theme::Color::muted());
        p.drawText(rect().adjusted(20, 20, -20, -20), Qt::AlignCenter | Qt::TextWordWrap, m_placeholder);
        return;
    }
    p.setRenderHint(QPainter::Antialiasing);
    const double size = std::clamp(5.5 * std::sqrt(m_zoom) * std::sqrt(400.0 / std::max<qsizetype>(400, m_points.size())) + 1.5, 3.0, 9.0);
    const QRectF seen = QRectF(rect()).adjusted(-10, -10, 10, 10);
    const bool some = !m_chosen.isEmpty();
    // The chosen ones over the others.
    for (int turn = 0; turn < 2; ++turn) {
        for (int i = 0; i < m_points.size(); ++i) {
            const bool chosen = m_chosen.contains(i);
            if (chosen != (turn == 1))
                continue;
            const QPointF at = toWidget(m_points.at(i));
            if (!seen.contains(at))
                continue;
            QColor color = m_colors.value(i, QColor(0x33, 0x8c, 0xed));
            if (some && !chosen)
                color.setAlpha(70);
            p.setPen(chosen ? QPen(Theme::Color::text(), 1.2) : QPen(Theme::Color::base(), 0.8));
            p.setBrush(color);
            p.drawEllipse(at, size / 2 + (chosen ? 0.8 : 0.0), size / 2 + (chosen ? 0.8 : 0.0));
        }
    }
    if (m_hover >= 0) {
        p.setPen(QPen(Theme::Color::text(), 2));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(toWidget(m_points.at(m_hover)), size / 2 + 4, size / 2 + 4);
    }
    if (m_lasso.size() > 1) {
        QColor inside = Theme::Color::accent();
        inside.setAlpha(40);
        p.setPen(QPen(Theme::Color::accent(), 1.5));
        p.setBrush(inside);
        p.drawPolygon(m_lasso);
    }
}

void ScatterMap::mousePressEvent(QMouseEvent *event)
{
    if (m_points.isEmpty())
        return;
    m_dragFrom = event->position();
    m_moving = event->button() != Qt::LeftButton;
    m_lasso.clear();
    if (!m_moving)
        m_lasso << event->position();
    else
        setCursor(Qt::ClosedHandCursor);
}

void ScatterMap::mouseMoveEvent(QMouseEvent *event)
{
    if (m_moving) {
        const QPointF moved = event->position() - m_dragFrom;
        const double side = std::max(40, std::min(width(), height()) - 24) * m_zoom;
        m_middle -= moved / side;
        m_dragFrom = event->position();
        update();
        return;
    }
    if (event->buttons() & Qt::LeftButton) {
        m_lasso << event->position();
        update();
        return;
    }
    const int point = pointAt(event->position());
    if (point != m_hover) {
        m_hover = point;
        update();
        emit hovered(point);
    }
}

void ScatterMap::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_moving) {
        m_moving = false;
        setCursor(Qt::CrossCursor);
        return;
    }
    if (m_lasso.isEmpty())
        return;
    const QPolygonF lasso = m_lasso;
    m_lasso.clear();
    const bool add = event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier);
    const QRectF around = lasso.boundingRect();
    if (around.width() < 4 && around.height() < 4) {
        const int point = pointAt(event->position());
        QSet<int> chosen = add ? m_chosen : QSet<int>();
        if (point >= 0 && add && chosen.contains(point))
            chosen.remove(point);
        else if (point >= 0)
            chosen.insert(point);
        setChosen(chosen);
        if (point >= 0 && !add)
            emit pointClicked(point);
        return;
    }
    QSet<int> chosen = add ? m_chosen : QSet<int>();
    for (int i = 0; i < m_points.size(); ++i) {
        const QPointF at = toWidget(m_points.at(i));
        if (around.contains(at) && lasso.containsPoint(at, Qt::OddEvenFill))
            chosen.insert(i);
    }
    setChosen(chosen);
}

void ScatterMap::wheelEvent(QWheelEvent *event)
{
    if (m_points.isEmpty())
        return;
    const double factor = std::pow(1.2, event->angleDelta().y() / 120.0);
    const double zoom = std::clamp(m_zoom * factor, 0.5, 60.0);
    // The place under the pointer stays where it is.
    const double before = std::max(40, std::min(width(), height()) - 24) * m_zoom;
    const double after = before * zoom / m_zoom;
    const QPointF off = event->position() - QPointF(width() / 2.0, height() / 2.0);
    m_middle += off / before - off / after;
    m_zoom = zoom;
    update();
    event->accept();
}

void ScatterMap::leaveEvent(QEvent *)
{
    if (m_hover >= 0) {
        m_hover = -1;
        update();
        emit hovered(-1);
    }
}
