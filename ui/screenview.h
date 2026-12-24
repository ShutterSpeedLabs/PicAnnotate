#ifndef SCREENVIEW_H
#define SCREENVIEW_H

#include "../core/annoshape.h"
#include "../core/screens.h"

#include <QColor>
#include <QHash>
#include <QImage>
#include <QPointer>
#include <QWidget>

#include <functional>

class ImagePane;
class Project;
class QGridLayout;
class QLabel;
class QListWidget;
class QSlider;
class QTimer;
class QToolButton;
class SoundStrip;

// A stretch of video that plays: the picture, and a line of time.
class ClipPlayer : public QWidget
{
    Q_OBJECT
public:
    explicit ClipPlayer(QWidget *parent = nullptr);
    // The first and the last frame; `rate` in frames per second.
    void setClip(int from, int to, double rate, const std::function<QImage(int)> &frameAt);
    void stop();
    bool isPlaying() const;
    int current() const;

protected:
    void hideEvent(QHideEvent *event) override;

private:
    void showFrame(int offset);

    std::function<QImage(int)> m_frameAt;
    int m_from = 0;
    double m_rate = 25.0;
    ImagePane *m_pane;
    QSlider *m_slider;
    QToolButton *m_play;
    QLabel *m_time;
    QTimer *m_timer;
};

// One labelling screen with its parts, for one image, stretch or comparison at a time.
class ScreenView : public QWidget
{
    Q_OBJECT
public:
    explicit ScreenView(const Screen &screen, QWidget *parent = nullptr);

    // What it is about now.
    struct Item
    {
        QImage image;
        QString imageNote;
        QVector<AnnoShape> shapes;
        QHash<int, QColor> colors;
        QImage second;
        QString secondNote;          // or why there is none
        QVector<AnnoShape> secondShapes;
        QString sound;               // a file
        double soundFrom = 0.0;      // seconds
        double soundTo = -1.0;       // below zero: to its end
        int from = -1;               // of a stretch
        int to = -1;
        double rate = 0.0;
        std::function<QImage(int)> frameAt;
        const Comparison *comparison = nullptr;
    };
    void setItem(const Item &item);

    // By the names of the parts. What is hidden has no answer.
    QVariantMap answers() const;
    void setAnswers(const QVariantMap &answers);
    // 1 to 9: chooses in the first question that has none yet. False when nobody wants it.
    bool pressDigit(int digit);

    // The drawing canvas of the main window, for the part that wants tools. It is handed
    // back with takeCanvas() before this goes away.
    void setCanvas(QWidget *canvas);
    QWidget *takeCanvas();
    bool wantsCanvas() const;
    ImagePane *imagePane() const { return m_image; }
    ImagePane *secondPane() const { return m_second; }

signals:
    void changed();

private:
    // What a part on the screen can do.
    struct Built
    {
        ScreenPart part;
        QWidget *box = nullptr;
        std::function<QVariant()> read;
        std::function<void(const QVariant &)> write;
        std::function<bool(int)> digit;
    };
    Built build(const ScreenPart &part);
    void showComparison(const Comparison *comparison);
    void updateShown();
    void note();

    Screen m_screen;
    QVector<Built> m_parts;
    QGridLayout *m_grid;
    ImagePane *m_image = nullptr;
    ImagePane *m_second = nullptr;
    ClipPlayer *m_clip = nullptr;
    SoundStrip *m_sound = nullptr;
    QWidget *m_canvasPlace = nullptr;
    QPointer<QWidget> m_canvas;
    QWidget *m_answersPlace = nullptr;
    QString m_better;
    bool m_quiet = false;
};

#endif // SCREENVIEW_H
