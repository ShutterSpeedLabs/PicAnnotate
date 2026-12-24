#ifndef IMAGEPANE_H
#define IMAGEPANE_H

#include "../core/annoshape.h"

#include <QColor>
#include <QHash>
#include <QImage>
#include <QWidget>

// An image with its shapes, only to look at: the wheel zooms, dragging moves. Two of them can
// be tied, so that they show the same part.
class ImagePane : public QWidget
{
    Q_OBJECT
public:
    explicit ImagePane(QWidget *parent = nullptr);

    void setImage(const QImage &image, const QString &note = QString());
    void setShapes(const QVector<AnnoShape> &shapes, const QHash<int, QColor> &colors);
    const QImage &image() const { return m_image; }
    // Instead of an image: "There is no second image".
    void setMessage(const QString &text);
    // Spots that were clicked, with numbers.
    void setMarks(const QVector<QPointF> &marks);

    // What is seen, as parts of the image: 0 to 1.
    QRectF visible() const;
    void show(const QRectF &visible);
    using QWidget::show;
    void fit();

    QPointF toImage(const QPointF &at) const;
    QPointF fromImage(const QPointF &at) const;

    QSize sizeHint() const override { return {480, 360}; }
    QSize minimumSizeHint() const override { return {120, 90}; }

signals:
    void visibleChanged(const QRectF &visible);
    void clicked(const QPointF &onImage);

protected:
    void paintEvent(QPaintEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    double fitting() const;
    void keepInside();
    void moved();

    QImage m_image;
    QString m_message;
    QVector<AnnoShape> m_shapes;
    QHash<int, QColor> m_colors;
    QVector<QPointF> m_marks;
    double m_scale = 0.0;            // screen pixels to one of the image; 0: as large as fits
    QPointF m_middle;                // of what is seen, on the image
    QPointF m_pressed;
    QPointF m_last;
    bool m_dragging = false;
};

#endif // IMAGEPANE_H
