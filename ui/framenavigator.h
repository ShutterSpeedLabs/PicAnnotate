#ifndef FRAMENAVIGATOR_H
#define FRAMENAVIGATOR_H

#include <QSlider>
#include <QVector>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTimer;

// The frame slider, with marks under it for frames that have shapes of their
// own and above it for track keyframes. Marks are binned by pixel column, so a
// 50k-frame video costs no more to draw than a short one.
class TimelineSlider : public QSlider
{
    Q_OBJECT
public:
    explicit TimelineSlider(QWidget *parent = nullptr);

    void setMarkers(const QVector<int> &annotatedFrames, const QVector<int> &keyframes);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QVector<int> m_annotated;
    QVector<int> m_keyframes;
};

class FrameNavigator : public QWidget
{
    Q_OBJECT
public:
    explicit FrameNavigator(QWidget *parent = nullptr);

    void setFrameCount(int count);
    void setCurrentFrame(int index);

    // Locks out playback and scrubbing. A tracking run advances frames on its own
    // timer and its tracker state assumes sequential frames, so letting the user
    // play or jump at the same time would have the two fight over the playhead.
    void setInteractionEnabled(bool enabled);
    bool isPlaying() const;

    // Sets playback speed from a source's native frame rate (fps). Pass 0
    // (or a source with no inherent rate) to fall back to the default speed.
    void setPlaybackFps(double fps);

    // Playback speed as a multiple of the source's rate.
    void setSpeed(double multiplier);
    double speed() const { return m_speed; }

    void setMarkers(const QVector<int> &annotatedFrames, const QVector<int> &keyframes);

public slots:
    // Play/pause from a shortcut; ignored while playback is locked out.
    void togglePlayback();

signals:
    void frameRequested(int index);

private slots:
    void onSliderValueChanged(int value);
    void onSpinBoxValueChanged(int value);
    void onPlayPauseClicked();
    void onTimerTick();

private:
    void updateLabel();
    void updateEnabledState();
    void updatePlayButton();
    void applyInterval();
    void requestFrame(int index);

    TimelineSlider *m_slider;
    QSpinBox *m_spinBox;
    QPushButton *m_playButton;
    QComboBox *m_speedBox;
    QLabel *m_countLabel;
    QTimer *m_timer;

    // While the slider is dragged, only the newest position is decoded: each
    // value change restarts nothing, it just updates what the next tick shows.
    QTimer *m_scrubTimer;
    int m_pendingScrub = -1;

    int m_frameCount = 0;
    int m_currentIndex = 0;
    int m_baseIntervalMs;
    double m_speed = 1.0;
    bool m_updatingFromCode = false;
    bool m_interactionEnabled = true;
};

#endif // FRAMENAVIGATOR_H
