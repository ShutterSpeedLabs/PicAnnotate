#ifndef CHARTS_H
#define CHARTS_H

#include "../io/datasetstatistics.h"

#include <QWidget>

// The charts of the statistics page. What can be clicked says so under the pointer, and
// every number is also written beside its bar.

// Bars from left to right, one below the other, with their names before and numbers after.
class BarChart : public QWidget
{
    Q_OBJECT
public:
    explicit BarChart(QWidget *parent = nullptr);
    void setChart(const DatasetStatistics::Chart &chart);
    const DatasetStatistics::Chart &chart() const { return m_chart; }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return QSize(220, sizeHint().height()); }

signals:
    void barClicked(const DatasetStatistics::Chart &chart, int bar);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    int rowHeight() const;
    int headHeight() const;
    int barAt(const QPoint &pos) const;

    DatasetStatistics::Chart m_chart;
    int m_hover = -1;
};

// Where on the images the objects lie: the more, the lighter.
class HeatMap : public QWidget
{
    Q_OBJECT
public:
    explicit HeatMap(QWidget *parent = nullptr);
    void setHeat(const QVector<int> &heat, int objects);
    QSize sizeHint() const override { return QSize(300, 225); }

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;

private:
    QVector<int> m_heat;
    int m_most = 0;
    int m_objects = 0;
};

// How often each two classes are on the same image, or how often a model takes one for
// the other.
class PairTable : public QWidget
{
    Q_OBJECT
public:
    explicit PairTable(QWidget *parent = nullptr);
    // `text` writes the hint for a cell.
    void setTable(const QStringList &rows, const QStringList &columns, const QVector<QVector<int>> &counts,
                  const std::function<QString(int row, int column)> &text);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

signals:
    void cellClicked(int row, int column);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    QPoint cellAt(const QPoint &pos) const;   // column, row; -1 beside them
    int nameWidth() const;
    int cellSize() const;

    QStringList m_rows;
    QStringList m_columns;
    QVector<QVector<int>> m_counts;
    std::function<QString(int, int)> m_text;
    int m_most = 0;
};

// Curves between 0 and 1 on both sides, such as precision over recall. The pointer reads the
// values off.
class CurveChart : public QWidget
{
    Q_OBJECT
public:
    struct Curve
    {
        QString name;
        QColor color;
        QVector<double> values;   // at 0 ... 1 from left to right, evenly spaced
        double mark = -1.0;       // where on the way a dot is drawn; -1 for none
    };
    explicit CurveChart(QWidget *parent = nullptr);
    void setCurves(const QString &title, const QString &across, const QString &up, const QVector<Curve> &curves);
    const QVector<Curve> &curves() const { return m_curves; }
    QSize sizeHint() const override { return QSize(380, 280); }
    QSize minimumSizeHint() const override { return QSize(260, 200); }

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    bool namesUp() const;
    QRectF plot() const;

    QString m_title, m_across, m_up;
    QVector<Curve> m_curves;
    double m_at = -1.0;           // under the pointer
};

namespace ChartColors {
// Magnitude, from hardly anything to the most: one hue on the dark surface.
QColor heat(double share);
// Kinds of things beside each other, in this order; there is no ninth.
QColor kind(int index);
constexpr int kKinds = 8;
}

#endif // CHARTS_H
