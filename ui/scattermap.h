#ifndef SCATTERMAP_H
#define SCATTERMAP_H

#include <QColor>
#include <QPointF>
#include <QPolygonF>
#include <QSet>
#include <QVector>
#include <QWidget>

// Dots on a plane, one per image or object. Drag around some of them to choose them, turn
// the wheel to go nearer, drag with the right or middle button to move.
class ScatterMap : public QWidget
{
    Q_OBJECT
public:
    explicit ScatterMap(QWidget *parent = nullptr);

    // Within 0 to 1.
    void setPoints(const QVector<QPointF> &points);
    void setColors(const QVector<QColor> &colors);
    int count() const { return int(m_points.size()); }
    QSet<int> chosen() const { return m_chosen; }
    void setChosen(const QSet<int> &chosen);
    void setPlaceholder(const QString &text);
    void showAll();

signals:
    void chosenChanged();
    void hovered(int point);      // -1 beside all of them
    void pointClicked(int point);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    QPointF toWidget(const QPointF &point) const;
    int pointAt(const QPointF &pos) const;

    QVector<QPointF> m_points;
    QVector<QColor> m_colors;
    QSet<int> m_chosen;
    QPolygonF m_lasso;
    QString m_placeholder;
    double m_zoom = 1.0;
    QPointF m_middle{0.5, 0.5};
    QPointF m_dragFrom;
    bool m_moving = false;
    int m_hover = -1;
};

#endif // SCATTERMAP_H
