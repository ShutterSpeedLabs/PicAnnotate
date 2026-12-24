#ifndef SOUNDVIEW_H
#define SOUNDVIEW_H

#include "../core/soundproject.h"
#include "../io/soundsamples.h"

#include <QImage>
#include <QTimer>
#include <QWidget>

// A recording as one sees it: time, the wave, pitches, and lanes with marks. Dragging on a
// lane makes a mark, its ends and its middle move it. The wheel makes time wider under the
// mouse, with Shift it goes along.
class SoundView : public QWidget
{
    Q_OBJECT
public:
    explicit SoundView(QWidget *parent = nullptr);

    void setSamples(const SoundSamples &samples);
    void setMarks(const QVector<SoundMark> &marks, const LabelSchema *classes, const QStringList &lanes);
    void setSelected(const QString &id);
    QString selected() const { return m_selected; }

    double playhead() const { return m_playhead; }
    // `follow`: keeps it in sight while it plays.
    void setPlayhead(double seconds, bool follow);
    double seconds() const { return m_seconds; }
    void showAll();
    void showRange(double from, double to);
    double from() const { return m_from; }
    double to() const { return m_to; }

    double timeAt(double x) const;
    double xOf(double time) const;
    QRectF laneRect(int lane) const;

    QSize sizeHint() const override { return {900, 420}; }
    QSize minimumSizeHint() const override { return {300, 220}; }

signals:
    void selectionChanged(const QString &id);
    void markDrawn(double from, double to, int lane);
    void markMoved(const QString &id, double from, double to, int lane);
    void markActivated(const QString &id);         // double-clicked
    void playheadMoved(double seconds);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    enum class Drag { None, New, Move, Start, End, Head };
    const SoundMark *markAt(const QPointF &at, Drag *part) const;
    int laneAt(double y) const;
    double lanesTop() const;
    void redrawSound();
    void setRange(double from, double to);

    SoundSamples m_samples;
    double m_seconds = 0.0;
    double m_from = 0.0;
    double m_to = 1.0;
    double m_playhead = 0.0;
    QVector<SoundMark> m_marks;
    const LabelSchema *m_classes = nullptr;
    QStringList m_lanes;
    QString m_selected;
    QImage m_wave;
    QImage m_pitches;
    QTimer m_later;            // the pitches take a moment: drawn when the range stays

    Drag m_drag = Drag::None;
    QPointF m_pressed;
    double m_grabbed = 0.0;
    double m_newFrom = 0.0, m_newTo = 0.0;
    int m_newLane = 0;
    SoundMark m_before;
};

#endif // SOUNDVIEW_H
