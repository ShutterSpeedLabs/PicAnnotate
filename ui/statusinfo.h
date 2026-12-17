#ifndef STATUSINFO_H
#define STATUSINFO_H

#include <QObject>
#include <QPointF>
#include <QSize>

class QColor;
class QLabel;
class QStatusBar;

// The permanent fields on the right of the status bar: pointer position and
// pixel value, zoom, image size, shape count and the active model. Transient
// messages keep the left side, as before.
//
// Each field has a fixed minimum width, so moving the pointer does not make the
// fields beside it jump.
class StatusInfo : public QObject
{
    Q_OBJECT
public:
    explicit StatusInfo(QStatusBar *bar);

public slots:
    void setCursor(const QPointF &imagePos, bool insideImage, const QColor &pixel);
    void clearCursor();
    void setZoom(double factor);
    void setImageSize(const QSize &size);
    void setShapeCount(int count);
    void setModel(const QString &text, const QString &toolTip);

private:
    QLabel *addField(QStatusBar *bar, const QString &widest, const QString &toolTip);

    QLabel *m_cursor;
    QLabel *m_pixel;
    QLabel *m_zoom;
    QLabel *m_image;
    QLabel *m_shapes;
    QLabel *m_model;
};

#endif // STATUSINFO_H
