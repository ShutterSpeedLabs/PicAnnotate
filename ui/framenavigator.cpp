#include "framenavigator.h"

#include "actionregistry.h"

#include <QBitArray>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>
#include <QStyle>
#include <QStyleOptionSlider>
#include <QTimer>
#include <QtGlobal>

namespace {
constexpr int kDefaultPlaybackIntervalMs = 100;
constexpr int kScrubIntervalMs = 40;
} // namespace

// ---- TimelineSlider -------------------------------------------------------------

TimelineSlider::TimelineSlider(QWidget *parent)
    : QSlider(Qt::Horizontal, parent)
{
    setMinimumHeight(24);
}

void TimelineSlider::setMarkers(const QVector<int> &annotatedFrames, const QVector<int> &keyframes)
{
    m_annotated = annotatedFrames;
    m_keyframes = keyframes;
    update();
}

void TimelineSlider::paintEvent(QPaintEvent *event)
{
    QSlider::paintEvent(event);
    if ((m_annotated.isEmpty() && m_keyframes.isEmpty()) || maximum() <= minimum())
        return;

    QStyleOptionSlider option;
    initStyleOption(&option);
    const QRect groove = style()->subControlRect(QStyle::CC_Slider, &option,
                                                 QStyle::SC_SliderGroove, this);
    const QRect handle = style()->subControlRect(QStyle::CC_Slider, &option,
                                                 QStyle::SC_SliderHandle, this);
    const int span = std::max(1, groove.width() - handle.width());
    const int left = groove.x() + handle.width() / 2;

    // One bit per pixel column: many frames land on the same column.
    const auto columns = [&](const QVector<int> &frames) {
        QBitArray bits(span + 1);
        for (int frame : frames) {
            if (frame < minimum() || frame > maximum())
                continue;
            bits.setBit(QStyle::sliderPositionFromValue(minimum(), maximum(), frame, span));
        }
        return bits;
    };

    QPainter painter(this);
    painter.setClipRegion(QRegion(rect()).subtracted(handle));
    const int centre = groove.center().y();

    const QBitArray annotated = columns(m_annotated);
    painter.setPen(QColor(0x6b, 0x8a, 0xb5));
    for (int x = 0; x < annotated.size(); ++x) {
        if (annotated.testBit(x))
            painter.drawLine(left + x, centre + 4, left + x, centre + 8);
    }

    const QBitArray keys = columns(m_keyframes);
    painter.setPen(QColor(0xf0, 0xb9, 0x5a));
    for (int x = 0; x < keys.size(); ++x) {
        if (keys.testBit(x))
            painter.drawLine(left + x, centre - 8, left + x, centre - 4);
    }
}

// ---- FrameNavigator -------------------------------------------------------------

FrameNavigator::FrameNavigator(QWidget *parent)
    : QWidget(parent)
    , m_slider(new TimelineSlider(this))
    , m_spinBox(new QSpinBox(this))
    , m_playButton(new QPushButton(this))
    , m_speedBox(new QComboBox(this))
    , m_countLabel(new QLabel(this))
    , m_timer(new QTimer(this))
    , m_scrubTimer(new QTimer(this))
    , m_baseIntervalMs(kDefaultPlaybackIntervalMs)
{
    for (const double speed : {0.25, 0.5, 1.0, 2.0, 4.0})
        m_speedBox->addItem(QStringLiteral("%1×").arg(speed), speed);
    m_speedBox->setCurrentIndex(2);
    m_speedBox->setToolTip(tr("Playback speed, relative to the video's own frame rate"));

    m_slider->setToolTip(tr("Marks below: frames with shapes of their own. Above: track keyframes."));
    m_scrubTimer->setSingleShot(true);
    m_scrubTimer->setInterval(kScrubIntervalMs);

    auto *layout = new QHBoxLayout(this);
    layout->addWidget(m_playButton);
    layout->addWidget(m_speedBox);
    layout->addWidget(m_slider, 1);
    layout->addWidget(m_spinBox);
    layout->addWidget(m_countLabel);

    // Typing 1500 goes there with Enter, not to 1, 15 and 150 on the way.
    m_spinBox->setKeyboardTracking(false);
    m_slider->setEnabled(false);
    m_spinBox->setEnabled(false);
    m_playButton->setEnabled(false);
    updatePlayButton();
    updateLabel();

    connect(m_slider, &QSlider::valueChanged, this, &FrameNavigator::onSliderValueChanged);
    connect(m_slider, &QSlider::sliderReleased, this, [this] {
        // Land exactly where the handle was let go.
        m_scrubTimer->stop();
        if (m_slider->value() != m_currentIndex)
            requestFrame(m_slider->value());
        m_pendingScrub = -1;
    });
    connect(m_scrubTimer, &QTimer::timeout, this, [this] {
        if (m_pendingScrub >= 0 && m_pendingScrub != m_currentIndex)
            requestFrame(m_pendingScrub);
        m_pendingScrub = -1;
    });
    connect(m_spinBox, QOverload<int>::of(&QSpinBox::valueChanged), this, &FrameNavigator::onSpinBoxValueChanged);
    connect(m_playButton, &QPushButton::clicked, this, &FrameNavigator::onPlayPauseClicked);
    connect(m_speedBox, &QComboBox::currentIndexChanged, this,
            [this] { setSpeed(m_speedBox->currentData().toDouble()); });
    connect(m_timer, &QTimer::timeout, this, &FrameNavigator::onTimerTick);
}

void FrameNavigator::setFrameCount(int count)
{
    m_frameCount = count;
    m_timer->stop();
    m_scrubTimer->stop();
    m_pendingScrub = -1;
    updatePlayButton();

    m_updatingFromCode = true;
    m_slider->setRange(0, qMax(0, count - 1));
    // Numbered from 1 like the "Frame 1 / N" label beside it; the slider and
    // everything behind them stay 0-based.
    m_spinBox->setRange(count > 0 ? 1 : 0, count);
    m_updatingFromCode = false;
    m_slider->setMarkers({}, {});

    updateEnabledState();
    updateLabel();
}

bool FrameNavigator::isPlaying() const
{
    return m_timer->isActive();
}

void FrameNavigator::setInteractionEnabled(bool enabled)
{
    m_interactionEnabled = enabled;

    if (!enabled && m_timer->isActive()) {
        m_timer->stop();
        updatePlayButton();
    }
    updateEnabledState();
}

void FrameNavigator::updateEnabledState()
{
    // Both conditions have to hold, so neither setFrameCount() nor
    // setInteractionEnabled() can re-enable controls the other one disabled.
    const bool usable = m_frameCount > 0 && m_interactionEnabled;
    m_slider->setEnabled(usable);
    m_spinBox->setEnabled(usable);
    m_playButton->setEnabled(usable);
    m_speedBox->setEnabled(usable);
}

void FrameNavigator::updatePlayButton()
{
    const bool playing = m_timer->isActive();
    m_playButton->setIcon(ActionRegistry::icon(playing ? QStringLiteral("pause") : QStringLiteral("play")));
    m_playButton->setText(playing ? tr("Pause") : tr("Play"));
}

void FrameNavigator::setCurrentFrame(int index)
{
    m_currentIndex = index;

    m_updatingFromCode = true;
    // While the user drags, the handle stays under their pointer rather than
    // jumping back to the frame that was decoded last.
    if (!m_slider->isSliderDown())
        m_slider->setValue(index);
    m_spinBox->setValue(index + 1);
    m_updatingFromCode = false;

    updateLabel();
}

void FrameNavigator::setMarkers(const QVector<int> &annotatedFrames, const QVector<int> &keyframes)
{
    m_slider->setMarkers(annotatedFrames, keyframes);
}

void FrameNavigator::onSliderValueChanged(int value)
{
    if (m_updatingFromCode)
        return;
    if (m_slider->isSliderDown()) {
        // Scrubbing: decode at most one frame per interval, always the newest.
        m_pendingScrub = value;
        if (!m_scrubTimer->isActive())
            m_scrubTimer->start();
        return;
    }
    requestFrame(value);
}

void FrameNavigator::onSpinBoxValueChanged(int value)
{
    if (!m_updatingFromCode && value >= 1)
        requestFrame(value - 1);
}

void FrameNavigator::togglePlayback()
{
    if (m_playButton->isEnabled())
        onPlayPauseClicked();
}

void FrameNavigator::onPlayPauseClicked()
{
    if (m_timer->isActive()) {
        m_timer->stop();
        updatePlayButton();
        return;
    }

    if (m_currentIndex + 1 >= m_frameCount)
        return;

    applyInterval();
    m_timer->start();
    updatePlayButton();
}

void FrameNavigator::setPlaybackFps(double fps)
{
    m_baseIntervalMs = fps > 0.0 ? qMax(1, qRound(1000.0 / fps)) : kDefaultPlaybackIntervalMs;
    applyInterval();
}

void FrameNavigator::setSpeed(double multiplier)
{
    m_speed = multiplier > 0.0 ? multiplier : 1.0;
    const int index = m_speedBox->findData(m_speed);
    if (index >= 0 && index != m_speedBox->currentIndex()) {
        const QSignalBlocker blocker(m_speedBox);
        m_speedBox->setCurrentIndex(index);
    }
    applyInterval();
}

void FrameNavigator::applyInterval()
{
    m_timer->setInterval(qMax(1, qRound(m_baseIntervalMs / m_speed)));
}

void FrameNavigator::onTimerTick()
{
    if (m_currentIndex + 1 >= m_frameCount) {
        m_timer->stop();
        updatePlayButton();
        return;
    }
    requestFrame(m_currentIndex + 1);
}

void FrameNavigator::updateLabel()
{
    m_countLabel->setText(m_frameCount > 0
        ? QString("Frame %1 / %2").arg(m_currentIndex + 1).arg(m_frameCount)
        : "No frames");
}

void FrameNavigator::requestFrame(int index)
{
    emit frameRequested(index);
}
