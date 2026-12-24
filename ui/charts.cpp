#include "charts.h"

#include "theme.h"

#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>

#include <algorithm>
#include <cmath>

namespace ChartColors {

QColor heat(double share)
{
    // Dark blue that still stands out from the surface, to nearly white.
    static const QColor steps[] = {QColor(0x17, 0x2b, 0x4a), QColor(0x17, 0x57, 0xac), QColor(0x25, 0x7d, 0xe0),
                                   QColor(0x51, 0x9c, 0xed), QColor(0x9d, 0xc8, 0xf7), QColor(0xe4, 0xf1, 0xff)};
    const double at = std::clamp(share, 0.0, 1.0) * 5.0;
    const int step = std::min(4, int(at));
    const double rest = at - step;
    const QColor &a = steps[step];
    const QColor &b = steps[step + 1];
    return QColor::fromRgbF(float(a.redF() + rest * (b.redF() - a.redF())), float(a.greenF() + rest * (b.greenF() - a.greenF())),
                            float(a.blueF() + rest * (b.blueF() - a.blueF())));
}

QColor kind(int index)
{
    static const QColor kinds[kKinds] = {QColor(0x33, 0x8c, 0xed), QColor(0xe7, 0x66, 0x24), QColor(0x00, 0xa8, 0x88), QColor(0xd2, 0x8e, 0x05),
                                         QColor(0xe2, 0x4d, 0x8b), QColor(0x0a, 0xac, 0x23), QColor(0x98, 0x87, 0xef), QColor(0xeb, 0x62, 0x63)};
    return index >= 0 && index < kKinds ? kinds[index] : QColor(0x7a, 0x82, 0x8e);
}

} // namespace ChartColors

namespace {

QString number(int n)
{
    return QLocale().toString(n);
}

} // namespace

// ---- bars ---------------------------------------------------------------------------------

BarChart::BarChart(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void BarChart::setChart(const DatasetStatistics::Chart &chart)
{
    m_chart = chart;
    m_hover = -1;
    updateGeometry();
    update();
}

int BarChart::rowHeight() const
{
    return fontMetrics().height() + 6;
}

int BarChart::headHeight() const
{
    const int note = m_chart.note.isEmpty() ? 0
                                            : fontMetrics().boundingRect(QRect(0, 0, std::max(200, width() - 24), 1000), Qt::TextWordWrap, m_chart.note).height() + 4;
    return fontMetrics().height() + 12 + note;
}

QSize BarChart::sizeHint() const
{
    return QSize(380, headHeight() + int(m_chart.bars.size()) * rowHeight() + 12);
}

int BarChart::barAt(const QPoint &pos) const
{
    const int row = (pos.y() - headHeight()) / rowHeight();
    return pos.y() >= headHeight() && row >= 0 && row < m_chart.bars.size() ? row : -1;
}

void BarChart::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), Theme::Color::base());
    QFont bold = font();
    bold.setBold(true);
    p.setFont(bold);
    p.setPen(Theme::Color::text());
    p.drawText(QRect(12, 6, width() - 24, fontMetrics().height() + 2), Qt::AlignLeft | Qt::AlignVCenter, m_chart.title);
    p.setFont(font());
    p.setPen(Theme::Color::muted());
    if (!m_chart.note.isEmpty())
        p.drawText(QRect(12, fontMetrics().height() + 9, width() - 24, 1000), Qt::TextWordWrap, m_chart.note);

    int names = 0;
    int numbers = 0;
    int most = 1;
    const int total = std::max(1, m_chart.total());
    const auto written = [&](const DatasetStatistics::Bar &bar) {
        return tr("%1 (%2 %)").arg(number(bar.count)).arg(100.0 * bar.count / total, 0, 'f', bar.count * 10 < total && bar.count > 0 ? 1 : 0);
    };
    for (const DatasetStatistics::Bar &bar : std::as_const(m_chart.bars)) {
        names = std::max(names, fontMetrics().horizontalAdvance(bar.name) + (bar.color.isValid() ? 16 : 0));
        numbers = std::max(numbers, fontMetrics().horizontalAdvance(written(bar)));
        most = std::max(most, bar.count);
    }
    names = std::min(names, width() * 2 / 5);
    const int left = 12 + names + 8;
    const int right = width() - 12 - numbers - 8;
    const int height = rowHeight();
    for (int i = 0; i < m_chart.bars.size(); ++i) {
        const DatasetStatistics::Bar &bar = m_chart.bars.at(i);
        const int top = headHeight() + i * height;
        if (i == m_hover)
            p.fillRect(QRect(4, top, width() - 8, height), Theme::Color::hover());
        int nameLeft = 12;
        if (bar.color.isValid()) {
            p.setPen(Qt::NoPen);
            p.setBrush(bar.color);
            p.drawEllipse(QRectF(12, top + height / 2.0 - 5, 10, 10));
            nameLeft += 16;
        }
        p.setPen(Theme::Color::text());
        const QRect nameRect(nameLeft, top, names - (nameLeft - 12), height);
        p.drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter, fontMetrics().elidedText(bar.name, Qt::ElideMiddle, nameRect.width()));
        const double length = std::max(0, right - left) * double(bar.count) / most;
        if (bar.count > 0) {
            QPainterPath path;
            const QRectF whole(left, top + 4, std::max(2.0, length), height - 8);
            const double round = std::min(4.0, whole.width() / 2.0);
            path.moveTo(whole.topLeft());
            path.lineTo(whole.right() - round, whole.top());
            path.quadTo(whole.topRight(), QPointF(whole.right(), whole.top() + round));
            path.lineTo(whole.right(), whole.bottom() - round);
            path.quadTo(whole.bottomRight(), QPointF(whole.right() - round, whole.bottom()));
            path.lineTo(whole.bottomLeft());
            path.closeSubpath();
            p.fillPath(path, i == m_hover ? ChartColors::kind(0).lighter(120) : ChartColors::kind(0));
        }
        // A class without objects is worth a colour, an empty bucket is not.
        p.setPen(bar.count == 0 && !m_chart.ordered ? QColor(0xf1, 0x8a, 0x59) : Theme::Color::muted());
        p.drawText(QRect(int(left + (bar.count > 0 ? std::max(2.0, length) : 0.0)) + 6, top, numbers + 8, height), Qt::AlignLeft | Qt::AlignVCenter, written(bar));
    }
}

void BarChart::mouseMoveEvent(QMouseEvent *event)
{
    const int bar = barAt(event->position().toPoint());
    if (bar != m_hover) {
        m_hover = bar;
        update();
    }
    const bool images = bar >= 0 && !m_chart.bars.at(bar).frames.isEmpty();
    setCursor(images ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if (images) {
        QToolTip::showText(event->globalPosition().toPoint(),
                           tr("%1: %2\nClick to see the %n image(s)", nullptr, int(m_chart.bars.at(bar).frames.size()))
                               .arg(m_chart.bars.at(bar).name, number(m_chart.bars.at(bar).count)), this);
    } else {
        QToolTip::hideText();
    }
}

void BarChart::mouseReleaseEvent(QMouseEvent *event)
{
    const int bar = barAt(event->position().toPoint());
    if (event->button() == Qt::LeftButton && bar >= 0 && !m_chart.bars.at(bar).frames.isEmpty())
        emit barClicked(m_chart, bar);
}

void BarChart::leaveEvent(QEvent *)
{
    m_hover = -1;
    update();
}

// ---- where the objects lie ------------------------------------------------------------------

HeatMap::HeatMap(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setMinimumSize(200, 150);
}

void HeatMap::setHeat(const QVector<int> &heat, int objects)
{
    m_heat = heat;
    m_objects = objects;
    m_most = heat.isEmpty() ? 0 : *std::max_element(heat.begin(), heat.end());
    update();
}

void HeatMap::paintEvent(QPaintEvent *)
{
    using DatasetStatistics::kHeat;
    QPainter p(this);
    p.fillRect(rect(), Theme::Color::base());
    if (m_most <= 0 || m_heat.size() < kHeat * kHeat) {
        p.setPen(Theme::Color::muted());
        p.drawText(rect(), Qt::AlignCenter, tr("There are no objects yet"));
        return;
    }
    for (int y = 0; y < kHeat; ++y) {
        for (int x = 0; x < kHeat; ++x) {
            const QRect cell(QPoint(x * width() / kHeat, y * height() / kHeat), QPoint((x + 1) * width() / kHeat - 1, (y + 1) * height() / kHeat - 1));
            const int n = m_heat.at(y * kHeat + x);
            p.fillRect(cell, n == 0 ? Theme::Color::base() : ChartColors::heat(double(n) / m_most));
        }
    }
    p.setPen(Theme::Color::border());
    p.drawRect(rect().adjusted(0, 0, -1, -1));
}

void HeatMap::mouseMoveEvent(QMouseEvent *event)
{
    using DatasetStatistics::kHeat;
    const int x = int(event->position().x()) * kHeat / std::max(1, width());
    const int y = int(event->position().y()) * kHeat / std::max(1, height());
    if (x < 0 || y < 0 || x >= kHeat || y >= kHeat || m_heat.size() < kHeat * kHeat)
        return;
    QToolTip::showText(event->globalPosition().toPoint(),
                       tr("%1 of %2 objects reach here").arg(number(m_heat.at(y * kHeat + x)), number(m_objects)), this);
}

// ---- pairs of classes ------------------------------------------------------------------------

PairTable::PairTable(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(true);
}

void PairTable::setTable(const QStringList &rows, const QStringList &columns, const QVector<QVector<int>> &counts,
                         const std::function<QString(int, int)> &text)
{
    m_rows = rows;
    m_columns = columns;
    m_counts = counts;
    m_text = text;
    m_most = 0;
    for (const QVector<int> &row : counts) {
        for (int n : row)
            m_most = std::max(m_most, n);
    }
    updateGeometry();
    update();
}

int PairTable::nameWidth() const
{
    int width = 60;
    for (const QStringList &names : {m_rows, m_columns}) {
        for (const QString &name : names)
            width = std::max(width, fontMetrics().horizontalAdvance(name) + 12);
    }
    return std::min(width, 160);
}

int PairTable::cellSize() const
{
    return std::max(fontMetrics().height() + 8, fontMetrics().horizontalAdvance(number(m_most)) + 10);
}

QSize PairTable::sizeHint() const
{
    if (m_rows.isEmpty())
        return QSize(100, 20);
    return QSize(nameWidth() + int(m_columns.size()) * cellSize() + 4, nameWidth() + int(m_rows.size()) * cellSize() + 4);
}

QPoint PairTable::cellAt(const QPoint &pos) const
{
    const int side = cellSize();
    if (pos.x() < nameWidth() || pos.y() < nameWidth())
        return QPoint(-1, -1);
    const QPoint cell((pos.x() - nameWidth()) / side, (pos.y() - nameWidth()) / side);
    return cell.x() < m_columns.size() && cell.y() < m_rows.size() ? cell : QPoint(-1, -1);
}

void PairTable::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), Theme::Color::base());
    if (m_rows.isEmpty())
        return;
    const int names = nameWidth();
    const int side = cellSize();
    p.setPen(Theme::Color::text());
    for (int row = 0; row < m_rows.size(); ++row) {
        const QRect name(4, names + row * side, names - 10, side);
        p.drawText(name, Qt::AlignRight | Qt::AlignVCenter, fontMetrics().elidedText(m_rows.at(row), Qt::ElideMiddle, name.width()));
    }
    for (int column = 0; column < m_columns.size(); ++column) {
        p.save();
        p.translate(names + column * side + side / 2.0, names - 6);
        p.rotate(-90);
        p.drawText(QRect(0, -side / 2, names - 10, side), Qt::AlignLeft | Qt::AlignVCenter,
                   fontMetrics().elidedText(m_columns.at(column), Qt::ElideMiddle, names - 10));
        p.restore();
    }
    for (int row = 0; row < m_rows.size(); ++row) {
        for (int column = 0; column < m_columns.size(); ++column) {
            const int n = m_counts.value(row).value(column);
            const QRect cell(names + column * side, names + row * side, side - 2, side - 2);
            // By the root: with one common class all others would be black.
            const double share = m_most > 0 ? std::sqrt(double(n) / m_most) : 0.0;
            p.fillRect(cell, n == 0 ? Theme::Color::panel() : ChartColors::heat(share));
            if (n > 0) {
                p.setPen(share > 0.65 ? QColor(0x10, 0x18, 0x24) : Theme::Color::text());
                p.drawText(cell, Qt::AlignCenter, number(n));
            }
        }
    }
}

void PairTable::mouseMoveEvent(QMouseEvent *event)
{
    const QPoint cell = cellAt(event->position().toPoint());
    const bool any = cell.x() >= 0 && m_counts.value(cell.y()).value(cell.x()) > 0;
    setCursor(any ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if (cell.x() >= 0 && m_text)
        QToolTip::showText(event->globalPosition().toPoint(), m_text(cell.y(), cell.x()), this);
}

void PairTable::mouseReleaseEvent(QMouseEvent *event)
{
    const QPoint cell = cellAt(event->position().toPoint());
    if (event->button() == Qt::LeftButton && cell.x() >= 0 && m_counts.value(cell.y()).value(cell.x()) > 0)
        emit cellClicked(cell.y(), cell.x());
}

// ---- curves -------------------------------------------------------------------------------

CurveChart::CurveChart(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
}

void CurveChart::setCurves(const QString &title, const QString &across, const QString &up, const QVector<Curve> &curves)
{
    m_title = title;
    m_across = across;
    m_up = up;
    m_curves = curves;
    m_at = -1.0;
    update();
}

bool CurveChart::namesUp() const
{
    return m_curves.size() <= 1 && !m_up.isEmpty() && !m_title.contains(m_up, Qt::CaseInsensitive);
}

QRectF CurveChart::plot() const
{
    const int line = fontMetrics().height();
    // Under the title comes what the curves are, or what goes up.
    const int legend = m_curves.size() > 1 ? line + 6 : namesUp() ? line + 2 : 0;
    return QRectF(rect()).adjusted(fontMetrics().horizontalAdvance(QStringLiteral("0.00")) + 22, line + 14 + legend, -16, -(2 * line + 14));
}

void CurveChart::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), Theme::Color::base());
    const int line = fontMetrics().height();
    QFont bold = font();
    bold.setBold(true);
    p.setFont(bold);
    p.setPen(Theme::Color::text());
    p.drawText(QRect(12, 6, width() - 24, line + 2), Qt::AlignLeft | Qt::AlignVCenter,
               QFontMetrics(bold).elidedText(m_title, Qt::ElideRight, width() - 24));
    p.setFont(font());
    const QRectF area = plot();
    if (area.width() < 40 || area.height() < 40)
        return;
    if (m_curves.size() > 1) {
        int left = 12;
        for (const Curve &curve : std::as_const(m_curves)) {
            p.setPen(Qt::NoPen);
            p.setBrush(curve.color);
            p.drawRoundedRect(QRectF(left, line + 12 + line / 2.0 - 2, 14, 4), 2, 2);
            p.setPen(Theme::Color::text());
            const QString name = fontMetrics().elidedText(curve.name, Qt::ElideMiddle, std::max(60, width() / int(m_curves.size()) - 40));
            p.drawText(QRect(left + 20, line + 12, width(), line), Qt::AlignLeft | Qt::AlignVCenter, name);
            left += 20 + fontMetrics().horizontalAdvance(name) + 16;
        }
    }
    p.setPen(QPen(Theme::Color::border(), 1));
    for (int i = 0; i <= 4; ++i) {
        const double y = area.bottom() - area.height() * i / 4.0;
        p.setPen(QPen(Theme::Color::border(), 1));
        p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
        p.setPen(Theme::Color::muted());
        p.drawText(QRectF(0, y - line / 2.0, area.left() - 6, line), Qt::AlignRight | Qt::AlignVCenter, QString::number(i / 4.0, 'f', 2));
        const double x = area.left() + area.width() * i / 4.0;
        p.drawText(QRectF(x - 30, area.bottom() + 4, 60, line), Qt::AlignCenter, QString::number(i / 4.0, 'g', 2));
    }
    p.drawText(QRectF(area.left(), area.bottom() + 4 + line, area.width(), line), Qt::AlignCenter, m_across);
    p.drawText(QRectF(12, area.top() - line - 1, area.width(), line), Qt::AlignLeft | Qt::AlignVCenter, namesUp() ? m_up : QString());
    const auto point = [&area](const Curve &curve, double at) {
        const double place = at * double(curve.values.size() - 1);
        const int before = std::clamp(int(place), 0, int(curve.values.size()) - 1);
        const int after = std::min(before + 1, int(curve.values.size()) - 1);
        const double value = curve.values.at(before) + (place - before) * (curve.values.at(after) - curve.values.at(before));
        return QPointF(area.left() + area.width() * at, area.bottom() - area.height() * std::clamp(value, 0.0, 1.0));
    };
    for (const Curve &curve : std::as_const(m_curves)) {
        if (curve.values.size() < 2)
            continue;
        QPainterPath path(point(curve, 0.0));
        for (int i = 1; i < curve.values.size(); ++i)
            path.lineTo(point(curve, double(i) / double(curve.values.size() - 1)));
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(curve.color, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
        if (curve.mark >= 0.0) {
            p.setPen(QPen(Theme::Color::base(), 2));
            p.setBrush(curve.color);
            p.drawEllipse(point(curve, std::min(1.0, curve.mark)), 5, 5);
        }
    }
    if (m_at < 0.0)
        return;
    p.setPen(QPen(Theme::Color::muted(), 1, Qt::DashLine));
    const double x = area.left() + area.width() * m_at;
    p.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
    for (const Curve &curve : std::as_const(m_curves)) {
        if (curve.values.size() < 2)
            continue;
        p.setPen(QPen(Theme::Color::base(), 2));
        p.setBrush(curve.color);
        p.drawEllipse(point(curve, m_at), 4, 4);
    }
}

void CurveChart::mouseMoveEvent(QMouseEvent *event)
{
    const QRectF area = plot();
    const double at = (event->position().x() - area.left()) / std::max(1.0, area.width());
    m_at = at >= 0.0 && at <= 1.0 && area.adjusted(0, -6, 0, 6).contains(event->position()) ? at : -1.0;
    update();
    if (m_at < 0.0) {
        QToolTip::hideText();
        return;
    }
    QStringList lines{QStringLiteral("%1 %2").arg(m_across, QString::number(m_at, 'f', 2))};
    for (const Curve &curve : std::as_const(m_curves)) {
        if (curve.values.size() >= 2)
            lines << QStringLiteral("%1: %2 %3").arg(curve.name, m_up, QString::number(curve.values.at(qRound(m_at * double(curve.values.size() - 1))), 'f', 2));
    }
    QToolTip::showText(event->globalPosition().toPoint(), lines.join(QLatin1Char('\n')), this);
}

void CurveChart::leaveEvent(QEvent *event)
{
    m_at = -1.0;
    update();
    QWidget::leaveEvent(event);
}
