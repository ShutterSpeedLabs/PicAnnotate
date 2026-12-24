#ifndef EDGEPATH_H
#define EDGEPATH_H

#include <QImage>
#include <QPoint>
#include <QPointF>
#include <QVector>

#include <memory>

// Follows the edges in an image from one point to another ("intelligent scissors",
// Mortensen and Barrett, 1995; the calculation is OpenCV's).
class EdgePath
{
public:
    EdgePath();
    ~EdgePath();

    void setImage(const QImage &image);
    // Prepares the ways from here; takes a moment. False outside of the image.
    bool begin(const QPointF &from);
    bool hasBegun() const { return m_begun; }
    // The way there, both ends included, with as few points as follow it. Quick, for while
    // the pointer moves.
    QVector<QPointF> to(const QPointF &point) const;

private:
    struct Tool;
    std::unique_ptr<Tool> m_tool;
    QImage m_image;
    QRect m_area;       // what was looked at, around the beginning
    QPointF m_from;
    bool m_begun = false;
    static constexpr int kReach = 420;   // pixels to each side
};

#endif // EDGEPATH_H
