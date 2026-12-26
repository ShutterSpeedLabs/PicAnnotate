#ifndef SCORESPAGE_H
#define SCORESPAGE_H

#include "../ai/imageindex.h"
#include "../ai/modelspec.h"
#include "../io/detectionscores.h"
#include "../io/modelruns.h"

#include <QHash>
#include <QWidget>

#include <functional>
#include <memory>
#include <optional>

class BarChart;
class CurveChart;
class PairTable;
class Project;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QTableWidget;
class QToolButton;

// How good a model is on these images: average precision, curves, which classes are taken
// for each other and which mistakes there are. Two models beside each other, and the images
// that a model is least sure of. Every number leads to its images.
class ScoresPage : public QWidget
{
    Q_OBJECT
public:
    struct Host
    {
        std::function<QList<int>()> searched;    // the images of the search
        // Has a model look at these images; empty for all that are labelled.
        std::function<void(ModelTask task, const QList<int> &frames, const std::function<void(const ModelRun &, const QString &error)> &)> run;
        std::function<ProjectPredictions()> predictions;
        std::function<std::shared_ptr<void>()> holdStill;   // see ExplorerWindow::Host
        std::function<const ImageIndex *()> index;   // of all images, or nothing
    };
    ScoresPage(const Project &project, const Host &host, QWidget *parent = nullptr);

    const std::optional<DetectionScores::Result> &result() const { return m_result; }
    // Another run is kept and shown.
    void add(ModelRun run);
    void projectChanged();        // the labels are others now: worked out anew when asked
    void refresh();               // the page has come into sight
    bool isOld() const { return m_old; }

signals:
    void workedOut();             // isOld() may be another now
    void imagesWanted(const QVector<int> &frames, const QString &title, const QHash<int, QString> &notes);

private:
    void fillRuns(const QString &chosen);
    void compute();
    void show();
    void showCurve();
    void newRun(ModelTask task);
    void fromFile(bool folder);
    void leastSure();
    void setNote(const QString &text, bool problem = false);
    QVector<int> framesOf(const DetectionScores::Result &result, DetectionScores::Mistake::Kind kind, int labelId = -2) const;

    const Project &m_project;
    Host m_host;
    ModelRun m_run;
    ModelRun m_otherRun;
    std::optional<DetectionScores::Result> m_result;
    std::optional<DetectionScores::Result> m_other;
    bool m_old = true;
    bool m_listed = false;

    QComboBox *m_runs;
    QComboBox *m_others;
    QToolButton *m_new;
    QPushButton *m_remove;
    QCheckBox *m_outlines;
    QDoubleSpinBox *m_overlap;
    QDoubleSpinBox *m_threshold;
    QCheckBox *m_searched;
    QPushButton *m_unsure;
    QPushButton *m_save;
    QLabel *m_note;
    QLabel *m_summary;
    QWidget *m_content;
    QTableWidget *m_table;
    CurveChart *m_curve;
    BarChart *m_mistakes;
    BarChart *m_against;
    PairTable *m_pairs;
};

#endif // SCORESPAGE_H
