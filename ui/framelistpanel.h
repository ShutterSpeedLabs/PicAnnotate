#ifndef FRAMELISTPANEL_H
#define FRAMELISTPANEL_H

#include <QAbstractListModel>
#include <QSet>
#include <QSortFilterProxyModel>
#include <QWidget>

class Project;
class PredictionStore;
class QComboBox;
class QLineEdit;
class QListView;

// One row per frame: its name, a status icon, and how many shapes it shows.
// Everything is computed when a row is painted, from the project as it is, so
// the model never holds a stale copy; changes only have to say which rows to
// repaint.
class FrameListModel : public QAbstractListModel
{
    Q_OBJECT
public:
    enum Role { StatusRole = Qt::UserRole + 1, ShapeCountRole, PredictionsRole, BoxesCompleteRole,
                ImageClassesRole, LeftOutRole };

    // Class ids of whole images, in frameHasClass() and the filter, start here:
    // they are numbered apart from those of shapes.
    static constexpr int kImageClasses = 1 << 24;

    enum class Status { NotStarted, InProgress, Done, DoneEmpty, NeedsFix, Checked };

    FrameListModel(const Project *project, const PredictionStore *predictions, QObject *parent);

    void reset();
    void frameChanged(int frame);
    void allChanged();
    void setCurrentFrame(int frame);
    int currentFrame() const { return m_currentFrame; }

    Status statusOf(int frame) const;
    int shapeCount(int frame) const;
    bool hasPredictions(int frame) const;
    bool boxesComplete(int frame) const;
    bool hasDraftText(int frame) const;   // text a model wrote, not accepted yet
    bool frameHasClass(int frame, int labelId) const;
    QString imageClassNames(int frame) const;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;

private:
    const Project *m_project;
    const PredictionStore *m_predictions;
    int m_currentFrame = -1;   // see currentFrame()
};

// Name, status and class filters over FrameListModel.
class FrameFilterProxy : public QSortFilterProxyModel
{
    Q_OBJECT
public:
    enum class StatusFilter {
        All, NotStarted, InProgress, Done, HasPredictions, BoxesNotComplete, TextToReview, NotChecked, NeedsFix, Checked,
        LeftOut,
        Listed   // those of setListed()
    };

    explicit FrameFilterProxy(QObject *parent = nullptr);

    void setNameFilter(const QString &text);
    void setStatusFilter(StatusFilter filter);
    void setClassFilter(int labelId);   // -1: any
    void setListed(const QSet<int> &frames);

    bool isFiltering() const;

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

private:
    void refilter();

    QString m_name;
    StatusFilter m_status = StatusFilter::All;
    QSet<int> m_listed;
    int m_classId = -1;
};

// The Frames dock: a filter bar over the frame list. Rows map to frame indices
// through the proxy, so callers deal in frames only.
class FrameListPanel : public QWidget
{
    Q_OBJECT
public:
    FrameListPanel(const Project *project, const PredictionStore *predictions,
                   QWidget *parent = nullptr);

    // A new source: every row and the class filter are rebuilt.
    void resetSource();
    void frameChanged(int frame);
    void allFramesChanged();
    void refreshClasses();

    // Lists only these, until another entry is chosen above the list. `title` names them there.
    void showOnly(const QList<int> &frames, const QString &title);

    // Whether the list shows only some of the frames, and the next of those after `frame`, or
    // before it with a negative step; -1 when there is none.
    bool isFiltering() const { return m_proxy->isFiltering(); }
    int shownFrameFrom(int frame, int step) const;

    // Highlights and scrolls to the frame on the canvas.
    void setCurrentFrame(int frame);

    QListView *listView() const { return m_list; }
    FrameListModel *model() const { return m_model; }

signals:
    void frameActivated(int frame);
    void contextMenuRequested(int frame, const QPoint &globalPos);

private:
    int frameAt(const QModelIndex &proxyIndex) const;
    void updateFilterNote();

    const Project *m_project;
    FrameListModel *m_model;
    FrameFilterProxy *m_proxy;
    QListView *m_list;
    QLineEdit *m_nameFilter;
    QComboBox *m_statusFilter;
    QComboBox *m_classFilter;
};

#endif // FRAMELISTPANEL_H
