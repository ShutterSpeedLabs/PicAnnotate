#ifndef VLMCHECKPAGE_H
#define VLMCHECKPAGE_H

#include "../ai/vlmcheck.h"

#include <QWidget>

#include <functional>

class FindingsView;
class Project;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QToolButton;
class ServerChooser;
class Thumbnails;

// Has vision-language models look at the dataset: what to check, which models, a trial on
// a few images first, and what they found.
class VlmCheckPage : public QWidget
{
    Q_OBJECT
public:
    // `searched` and `flagged` give the images of the search and of the measuring check.
    using Frames = std::function<QList<int>()>;
    VlmCheckPage(const Project &project, VlmCheckRun *run, Thumbnails *thumbnails, const Frames &searched, const Frames &flagged,
                 QWidget *parent = nullptr);

    FindingsView *findings() const { return m_view; }
    VlmCheck::Options options() const;
    // The user decided about some findings: how often the models are right.
    void noteJudgement(int right, int wrong);

private:
    void addOwn(const VlmCheck::OwnQuestion &own);
    void start(bool trial);
    void showProgress(int done, int total, bool second);
    void showResult();
    void updateButtons();
    QList<int> frames() const;

    const Project &m_project;
    VlmCheckRun *m_run;
    Frames m_searched;
    Frames m_flagged;
    bool m_trial = false;
    bool m_mine = false;       // the run was started here
    int m_right = 0;
    int m_wrong = 0;

    QToolButton *m_fold;
    QWidget *m_setup;
    QCheckBox *m_labels;
    QCheckBox *m_missing;
    QCheckBox *m_images;
    QCheckBox *m_texts;
    QLineEdit *m_about;
    QTableWidget *m_own;
    ServerChooser *m_first;
    QCheckBox *m_useSecond;
    ServerChooser *m_second;
    QComboBox *m_which;
    QSpinBox *m_sample;
    QPushButton *m_try;
    QPushButton *m_all;
    QPushButton *m_stop;
    QProgressBar *m_progress;
    QLabel *m_state;
    FindingsView *m_view;
};

#endif // VLMCHECKPAGE_H
