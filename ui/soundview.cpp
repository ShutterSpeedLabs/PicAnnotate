#include "soundview.h"

#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace {

constexpr double kRuler = 20.0;
constexpr double kLane = 46.0;
constexpr double kLeast = 0.02;      // seconds that a mark lasts at least

} // namespace

SoundView::SoundView(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_later.setSingleShot(true);
    m_later.setInterval(60);
    connect(&m_later, &QTimer::timeout, this, &SoundView::redrawSound);
}

void SoundView::setSamples(const SoundSamples &samples)
{
    m_samples = samples;
    m_seconds = samples.seconds();
    m_playhead = 0.0;
    showAll();
}

void SoundView::setMarks(const QVector<SoundMark> &marks, const LabelSchema *classes, const QStringList &lanes)
{
    m_marks = marks;
    m_classes = classes;
    const bool other = lanes.size() != m_lanes.size();
    m_lanes = lanes;
    if (other)
        redrawSound();
    update();
}

void SoundView::setSelected(const QString &id)
{
    if (m_selected == id)
        return;
    m_selected = id;
    // Brought into sight.
    for (const SoundMark &mark : std::as_const(m_marks)) {
        if (mark.id == id && (mark.to < m_from || mark.from > m_to)) {
            const double wide = m_to - m_from;
            setRange(mark.from - wide * 0.2, mark.from + wide * 0.8);
        }
    }
    update();
}

void SoundView::setPlayhead(double seconds, bool follow)
{
    m_playhead = std::clamp(seconds, 0.0, m_seconds);
    if (follow && (m_playhead < m_from || m_playhead > m_to - 0.05 * (m_to - m_from)) && m_to < m_seconds - 1e-6)
        setRange(m_playhead - 0.05 * (m_to - m_from), m_playhead + 0.95 * (m_to - m_from));
    update();
}

void SoundView::showAll()
{
    setRange(0.0, std::max(0.1, m_seconds));
}

void SoundView::showRange(double from, double to)
{
    setRange(from, to);
}

void SoundView::setRange(double from, double to)
{
    const double all = std::max(0.1, m_seconds), wide = std::clamp(to - from, 0.05, all);
    m_from = std::clamp(from, 0.0, all - wide);
    m_to = m_from + wide;
    m_wave = QImage();
    m_later.start();
    update();
}

double SoundView::timeAt(double x) const
{
    return m_from + (m_to - m_from) * x / std::max(1, width());
}

double SoundView::xOf(double time) const
{
    return (time - m_from) / (m_to - m_from) * width();
}

double SoundView::lanesTop() const
{
    return std::max(kRuler + 60.0, height() - kLane * m_lanes.size());
}

QRectF SoundView::laneRect(int lane) const
{
    return QRectF(0, lanesTop() + lane * kLane, width(), kLane);
}

int SoundView::laneAt(double y) const
{
    const int lane = int(std::floor((y - lanesTop()) / kLane));
    return lane < 0 || lane >= m_lanes.size() ? -1 : lane;
}

void SoundView::redrawSound()
{
    const double all = lanesTop() - kRuler;
    const QSize wave(width(), int(all * 0.42)), pitches(width(), int(all) - int(all * 0.42) - 2);
    if (wave.isEmpty() || pitches.isEmpty())
        return;
    m_wave = QImage(wave, QImage::Format_ARGB32_Premultiplied);
    m_wave.fill(Qt::transparent);
    QPainter painter(&m_wave);
    painter.setPen(QColor(18, 165, 148));
    const QVector<QPair<float, float>> outline = m_samples.outline(m_from, m_to, wave.width());
    // Quiet recordings are drawn larger.
    float most = 0.05f;
    for (const auto &[low, high] : outline)
        most = std::max({most, -low, high});
    const double half = wave.height() / 2.0;
    for (int x = 0; x < outline.size(); ++x)
        painter.drawLine(QPointF(x, half - half * outline.at(x).second / most), QPointF(x, half - half * outline.at(x).first / most + 0.5));
    painter.end();
    m_pitches = m_samples.spectrogram(m_from, m_to, QSize(std::min(pitches.width(), 1400), std::min(pitches.height(), 200)));
    update();
}

void SoundView::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.fillRect(rect(), palette().color(QPalette::Base));
    const double top = lanesTop(), all = top - kRuler;
    // Time: about ten lines, at round numbers.
    const double wide = m_to - m_from;
    double step = std::pow(10.0, std::floor(std::log10(wide / 6.0)));
    for (const double factor : {2.0, 2.5, 2.0}) {
        if (wide / step > 12.0)
            step *= factor;
    }
    painter.setPen(palette().color(QPalette::Mid));
    const auto text = [step](double time) {
        const int minutes = int(time) / 60;
        const double rest = time - minutes * 60;
        return minutes > 0 ? QStringLiteral("%1:%2").arg(minutes).arg(rest, step < 1.0 ? 5 : 2, 'f', step < 1.0 ? 2 : 0, QLatin1Char('0')) : QString::number(rest, 'f', step < 0.1 ? 2 : step < 1.0 ? 1 : 0);
    };
    for (double time = std::ceil(m_from / step) * step; time <= m_to; time += step) {
        const double x = xOf(time);
        painter.setPen(palette().color(QPalette::Mid));
        painter.drawLine(QPointF(x, kRuler - 5), QPointF(x, height()));
        painter.setPen(palette().color(QPalette::Text));
        painter.drawText(QRectF(x + 3, 0, 80, kRuler), Qt::AlignVCenter | Qt::AlignLeft, text(time));
    }
    if (m_samples.isEmpty()) {
        painter.setPen(palette().color(QPalette::PlaceholderText));
        painter.drawText(QRectF(0, kRuler, width(), all), Qt::AlignCenter, tr("No recording is open"));
    } else {
        if (!m_wave.isNull())
            painter.drawImage(QRectF(0, kRuler, width(), all * 0.42), m_wave);
        if (!m_pitches.isNull())
            painter.drawImage(QRectF(0, kRuler + all * 0.42 + 2, width(), all * 0.58 - 2), m_pitches);
    }
    // Lanes and marks.
    painter.setRenderHint(QPainter::Antialiasing);
    for (int lane = 0; lane < m_lanes.size(); ++lane) {
        const QRectF row = laneRect(lane);
        painter.fillRect(row, palette().color(lane % 2 ? QPalette::Base : QPalette::AlternateBase));
        painter.setPen(palette().color(QPalette::PlaceholderText));
        painter.drawText(row.adjusted(5, 2, -5, -2), Qt::AlignTop | Qt::AlignLeft, m_lanes.at(lane));
    }
    const auto draw = [&](double from, double to, int lane, const QColor &colour, bool chosen, bool draft, const QString &words) {
        if (to < m_from || from > m_to || lane >= m_lanes.size())
            return;
        const QRectF row = laneRect(lane);
        const QRectF box(xOf(from), row.y() + 15, std::max(2.0, xOf(to) - xOf(from)), row.height() - 18);
        QColor fill = colour;
        fill.setAlpha(chosen ? 150 : 85);
        painter.setBrush(fill);
        painter.setPen(QPen(chosen ? palette().color(QPalette::Text) : colour, chosen ? 2.0 : 1.0, draft ? Qt::DashLine : Qt::SolidLine));
        painter.drawRoundedRect(box, 3, 3);
        if (chosen)
            painter.fillRect(QRectF(xOf(from), kRuler, std::max(1.0, xOf(to) - xOf(from)), all), QColor(255, 255, 255, 28));
        if (box.width() > 14) {
            painter.setPen(palette().color(QPalette::Text));
            painter.drawText(box.adjusted(4, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft, painter.fontMetrics().elidedText(words, Qt::ElideRight, int(box.width()) - 8));
        }
    };
    for (const SoundMark &mark : std::as_const(m_marks)) {
        const LabelClass *label = m_classes ? m_classes->findClass(mark.labelId) : nullptr;
        QStringList words{label ? label->name : QString(), mark.speaker, mark.text};
        words.removeAll(QString());
        const bool chosen = mark.id == m_selected;
        const bool moving = chosen && m_drag != Drag::None && m_drag != Drag::New && m_drag != Drag::Head;
        // Voices have colours of their own.
        const QColor colour = label ? label->color : mark.speaker.isEmpty() ? QColor(120, 150, 190) : QColor::fromHsv(int(qHash(mark.speaker, 7) % 360), 130, 210);
        draw(moving ? m_newFrom : mark.from, moving ? m_newTo : mark.to, moving ? m_newLane : mark.lane, colour, chosen, !mark.text.isEmpty() && mark.origin.isDraft(), words.join(QStringLiteral(": ")));
    }
    if (m_drag == Drag::New)
        draw(std::min(m_newFrom, m_newTo), std::max(m_newFrom, m_newTo), m_newLane, QColor(240, 185, 90), true, false, QString());
    if (m_playhead >= m_from && m_playhead <= m_to) {
        painter.setPen(QPen(QColor(240, 90, 80), 1.5));
        painter.drawLine(QPointF(xOf(m_playhead), 0), QPointF(xOf(m_playhead), height()));
    }
}

void SoundView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    m_later.start();
}

const SoundMark *SoundView::markAt(const QPointF &at, Drag *part) const
{
    const int lane = laneAt(at.y());
    const SoundMark *found = nullptr;
    for (const SoundMark &mark : m_marks) {
        if (mark.lane != lane || xOf(mark.to) < at.x() - 4 || xOf(mark.from) > at.x() + 4)
            continue;
        if (!found || mark.id == m_selected || (found->id != m_selected && mark.seconds() < found->seconds()))
            found = &mark;
    }
    if (found && part) {
        const double left = at.x() - xOf(found->from), right = xOf(found->to) - at.x();
        const double edge = std::min(7.0, (left + right) / 3.0);
        *part = left < edge ? Drag::Start : right < edge ? Drag::End : Drag::Move;
    }
    return found;
}

void SoundView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || m_samples.isEmpty())
        return;
    m_pressed = event->position();
    const int lane = laneAt(event->position().y());
    if (lane < 0) {
        m_drag = Drag::Head;
        setPlayhead(timeAt(event->position().x()), false);
        emit playheadMoved(m_playhead);
        return;
    }
    Drag part = Drag::None;
    if (const SoundMark *mark = markAt(event->position(), &part)) {
        const bool other = mark->id != m_selected;
        m_before = *mark;
        m_selected = mark->id;
        m_drag = part;
        m_grabbed = timeAt(event->position().x());
        m_newFrom = mark->from;
        m_newTo = mark->to;
        m_newLane = mark->lane;
        if (other)
            emit selectionChanged(m_selected);
    } else {
        m_drag = Drag::New;
        m_newFrom = m_newTo = std::clamp(timeAt(event->position().x()), 0.0, m_seconds);
        m_newLane = lane;
        if (!m_selected.isEmpty()) {
            m_selected.clear();
            emit selectionChanged(QString());
        }
    }
    update();
}

void SoundView::mouseMoveEvent(QMouseEvent *event)
{
    const double time = std::clamp(timeAt(event->position().x()), 0.0, m_seconds);
    if (m_drag == Drag::None) {
        Drag part = Drag::None;
        const SoundMark *mark = markAt(event->position(), &part);
        setCursor(!mark ? laneAt(event->position().y()) >= 0 ? Qt::CrossCursor : Qt::ArrowCursor : part == Drag::Move ? Qt::SizeAllCursor : Qt::SizeHorCursor);
        return;
    }
    const double by = timeAt(event->position().x()) - m_grabbed;
    switch (m_drag) {
    case Drag::Head:
        setPlayhead(time, false);
        emit playheadMoved(m_playhead);
        break;
    case Drag::New:
        m_newTo = time;
        break;
    case Drag::Start:
        m_newFrom = std::clamp(m_before.from + by, 0.0, m_before.to - kLeast);
        break;
    case Drag::End:
        m_newTo = std::clamp(m_before.to + by, m_before.from + kLeast, m_seconds);
        break;
    case Drag::Move: {
        const double moved = std::clamp(by, -m_before.from, m_seconds - m_before.to);
        m_newFrom = m_before.from + moved;
        m_newTo = m_before.to + moved;
        if (const int lane = laneAt(event->position().y()); lane >= 0)
            m_newLane = lane;
        break;
    }
    case Drag::None:
        break;
    }
    update();
}

void SoundView::mouseReleaseEvent(QMouseEvent *event)
{
    const Drag drag = m_drag;
    m_drag = Drag::None;
    const bool far = (event->position() - m_pressed).manhattanLength() > 3;
    if (drag == Drag::New && far && std::abs(m_newTo - m_newFrom) >= kLeast)
        emit markDrawn(std::min(m_newFrom, m_newTo), std::max(m_newFrom, m_newTo), m_newLane);
    else if (drag == Drag::New)
        emit playheadMoved(m_playhead = timeAt(event->position().x()));
    else if ((drag == Drag::Move || drag == Drag::Start || drag == Drag::End) && far)
        emit markMoved(m_selected, m_newFrom, m_newTo, m_newLane);
    update();
}

void SoundView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (const SoundMark *mark = markAt(event->position(), nullptr))
        emit markActivated(mark->id);
}

void SoundView::wheelEvent(QWheelEvent *event)
{
    if (m_samples.isEmpty())
        return;
    const double wide = m_to - m_from;
    const QPoint angle = event->angleDelta();
    if (event->modifiers().testFlag(Qt::ShiftModifier) || std::abs(angle.x()) > std::abs(angle.y())) {
        const double by = -(angle.x() != 0 ? angle.x() : angle.y()) / 1200.0 * wide * 2.0;
        setRange(m_from + by, m_to + by);
        return;
    }
    const double under = timeAt(event->position().x()), next = std::clamp(wide * std::pow(0.9985, angle.y()), 0.05, std::max(0.1, m_seconds));
    const double share = (under - m_from) / wide;
    setRange(under - share * next, under + (1.0 - share) * next);
}
