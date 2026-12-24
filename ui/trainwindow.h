#ifndef TRAINWINDOW_H
#define TRAINWINDOW_H

#include "../ai/trainrun.h"

#include <QDialog>

#include <functional>
#include <optional>

class LossChart;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTableWidget;
class TrainingPlace;

// AI > Train a Vision-Language Model: trains a vision-language model on an exported dataset with the
// script that lies beside it, and shows how it goes. The training is a program of
// its own and goes on when this window, or all of PicAnnotate, is closed.
class TrainWindow : public QDialog
{
    Q_OBJECT
public:
    // `makeRoom` gets the graphics card free (a chat model may fill it), then calls back.
    using MakeRoom = std::function<void(const std::function<void()> &)>;
    explicit TrainWindow(const MakeRoom &makeRoom, QWidget *parent = nullptr);

    // Shows the dataset in `folder`, and its run if there is one.
    void setFolder(const QString &folder);
    const TrainRun &run() const { return *m_run; }

signals:
    void exportRequested();                       // the user wants a dataset first
    void compareRequested(const QString &answers);

private:
    void chooseFolder();
    void showFolder();
    void showModels();
    void showRun();
    void start(bool goOn, bool scoreOnly = false);
    QStringList arguments(bool goOn, bool scoreOnly) const;
    void examinePython();
    void updateButtons();

    MakeRoom m_makeRoom;
    TrainRun *m_run;
    std::optional<VlmModel> m_model;
    QString m_script;
    bool m_pythonGood = false;
    bool m_fourBit = false;

    QLineEdit *m_folder;
    QLabel *m_folderState;
    QComboBox *m_base;
    QLabel *m_baseNote;
    QComboBox *m_imageSize;
    QDoubleSpinBox *m_epochs;
    QSpinBox *m_batch;
    QSpinBox *m_accumulate;
    QLineEdit *m_rate;
    QCheckBox *m_small;
    QSpinBox *m_quickSteps;
    QCheckBox *m_quick;
    QSpinBox *m_scoreSamples;
    QComboBox *m_scoreSplit;
    QLineEdit *m_python;
    TrainingPlace *m_place;
    QLabel *m_pythonState;

    QLabel *m_state;
    QProgressBar *m_progress;
    LossChart *m_chart;
    QTableWidget *m_scores;
    QPlainTextEdit *m_log;

    QPushButton *m_startButton;
    QPushButton *m_continueButton;
    QPushButton *m_scoreButton;
    QPushButton *m_stopButton;
    QPushButton *m_compareButton;
};

#endif // TRAINWINDOW_H
