#ifndef SHAPETABLEPANEL_H
#define SHAPETABLEPANEL_H

#include <QAbstractTableModel>
#include <QColor>
#include <QSet>
#include <QVector>
#include <QWidget>

#include "../core/annoshape.h"

class LabelSchema;
class QTableView;

// The shapes on the current frame, one row each, in the canvas's order.
class ShapeTableModel : public QAbstractTableModel
{
    Q_OBJECT
public:
    enum Column { VisibleColumn, LockColumn, ClassColumn, TypeColumn, SourceColumn,
                  ConfidenceColumn, TextColumn, ColumnCount };

    struct Row
    {
        AnnoShape shape;
        QString className;
        QColor color;
        bool hidden = false;
    };

    using QAbstractTableModel::QAbstractTableModel;

    void setRows(const QVector<Row> &rows);
    const QVector<Row> &rows() const { return m_rows; }

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

private:
    QVector<Row> m_rows;
};

// The "Shapes" dock: a table of the frame's shapes whose selection follows the
// canvas both ways. The eye and lock columns toggle on click; double-click
// relabels.
class ShapeTablePanel : public QWidget
{
    Q_OBJECT
public:
    explicit ShapeTablePanel(QWidget *parent = nullptr);

    // `hiddenRows` are the rows the canvas is not drawing (hidden shapes and
    // shapes of hidden classes).
    void setShapes(const QVector<AnnoShape> &shapes, const LabelSchema &schema,
                   const QSet<int> &hiddenRows);

    // Mirrors the canvas selection without echoing it back.
    void setSelectedRows(const QVector<int> &rows);
    QVector<int> selectedRows() const;

    QTableView *view() const { return m_view; }

signals:
    void selectionChanged(const QVector<int> &rows);
    void visibilityToggled(int row);
    void lockToggled(int row);
    void editRequested(int row);

private:
    ShapeTableModel *m_model;
    QTableView *m_view;
    bool m_settingSelection = false;
};

#endif // SHAPETABLEPANEL_H
