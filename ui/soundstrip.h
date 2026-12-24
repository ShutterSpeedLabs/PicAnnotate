#ifndef SOUNDSTRIP_H
#define SOUNDSTRIP_H

#include <QString>
#include <QWidget>

class QAudioOutput;
class QLabel;
class QMediaPlayer;
class QSlider;
class QToolButton;

// Plays a recording, or a stretch of one: a button and a line of time.
class SoundStrip : public QWidget
{
    Q_OBJECT
public:
    explicit SoundStrip(QWidget *parent = nullptr);
    // An empty file: nothing to hear. `to` below zero: to its end.
    void setSound(const QString &file, double from = 0.0, double to = -1.0);
    void stop();

    // The recording that belongs to an image: beside it, with its name.
    static QString besideImage(const QString &imagePath);

protected:
    void hideEvent(QHideEvent *event) override;

private:
    QMediaPlayer *m_player = nullptr;
    QAudioOutput *m_output = nullptr;
    QToolButton *m_play;
    QSlider *m_line;
    QLabel *m_time;
    qint64 m_from = 0;
    qint64 m_to = -1;
};

#endif // SOUNDSTRIP_H
