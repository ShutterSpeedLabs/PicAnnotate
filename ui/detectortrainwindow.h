#ifndef DETECTORTRAINWINDOW_H
#define DETECTORTRAINWINDOW_H

#include "../ai/trainrun.h"
#include "../core/projectnotes.h"
#include "../io/detectordataset.h"

#include <QDialog>
#include <QJsonObject>

#include <functional>
#include <memory>

class CurveChart;
class LossChart;
class Project;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTableWidget;
class TrainingPlace;

// AI > Train a Detector: trains a model of one's own on the open project, for boxes,
// outlines, turned boxes, keypoints or classes of whole images, and takes it into the
// program. Then on to the next round: the images it is least sure of are labelled, and it
// is trained again.
//
// The training is a program of its own and goes on when this window or PicAnnotate is
// closed.
class DetectorTrainWindow : public QDialog
{
    Q_OBJECT
public:
    struct Host
    {
        std::function<void(const std::function<void()> &then)> makeRoom;   // on the graphics card
        std::function<void(const DatasetSplit &)> keepSplit;
        std::function<void(const ProjectNotes &)> setNotes;
        // What is typed is taken over; nothing changes the project while the result lives.
        std::function<std::shared_ptr<void>()> beforeWriting;
    };
    DetectorTrainWindow(const Project &project, const Host &host, QWidget *parent = nullptr);

    const TrainRun &run() const { return *m_run; }
    DetectorDataset::Task task() const;
    // Another project was opened.
    void projectOpened();

signals:
    void scoreRequested();       // with the model that was just taken in
    void unsureRequested();
    void classifyRequested();

private:
    void showTask();
    void showRun();
    void showRounds();
    void updateButtons();
    void examinePython();
    // Whether what was found in it is enough for what is to be learnt.
    void judgePython();
    void start(bool goOn);
    void begin(bool goOn);
    void noteRound();
    void useModel();
    QStringList arguments(bool goOn) const;
    QString folder() const;
    QString output() const;
    // The checkpoint of the last round, if the same classes were learnt then.
    QString earlier() const;

    const Project &m_project;
    Host m_host;
    TrainRun *m_run;
    QJsonObject m_found;            // what the chosen Python has
    bool m_pythonGood = false;
    bool m_hasCard = false;

    QComboBox *m_task;
    QLabel *m_supply;
    QLineEdit *m_name;
    QComboBox *m_model;
    QLabel *m_modelNote;
    QComboBox *m_begin;
    QDoubleSpinBox *m_epochs;
    QSpinBox *m_batch;
    QSpinBox *m_size;
    QLineEdit *m_rate;
    QCheckBox *m_quick;
    QSpinBox *m_quickSteps;
    QSpinBox *m_heldOut;
    QLabel *m_split;
    QCheckBox *m_checked;
    QCheckBox *m_link;
    QLineEdit *m_folder;
    QLineEdit *m_python;
    TrainingPlace *m_place;
    QLabel *m_pythonState;

    QLabel *m_state;
    QProgressBar *m_progress;
    LossChart *m_loss;
    CurveChart *m_curve;
    QTableWidget *m_rounds;
    QPlainTextEdit *m_log;

    QPushButton *m_start;
    QPushButton *m_continue;
    QPushButton *m_stop;
    QPushButton *m_use;
    QPushButton *m_score;
    QPushButton *m_unsure;
};

#endif // DETECTORTRAINWINDOW_H
