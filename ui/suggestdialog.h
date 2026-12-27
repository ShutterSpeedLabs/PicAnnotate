#ifndef SUGGESTDIALOG_H
#define SUGGESTDIALOG_H

#include "../ai/classproposer.h"
#include "../ai/suggestrun.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
class QSpinBox;
class ServerChooser;

// AI > Suggest Labels: what is on the images, what is to be suggested, and by which models on
// which computer. First ten images, and when those are right all the others.
class SuggestDialog : public QDialog
{
    Q_OBJECT
public:
    explicit SuggestDialog(Project &project, QWidget *parent = nullptr);

    SuggestRun::Plan plan() const;
    QString computer() const;                  // id; empty for this one
    bool hasComputer() const;                  // it is asked for every run
    // A few from all over the project, or for tracks a short stretch.
    QList<int> trialFrames() const;
    QList<int> allFrames() const;

    void showProposal(const ClassProposer::Proposal &proposal);
    void showProgress(const QString &what, int done, int total);
    void setRunning(bool running, bool proposing = false);
    // After a run: what came of it. `left` images are for going on.
    void showSummary(const SuggestRun::Summary &summary, int left);
    void say(const QString &text, bool isProblem = false);
    void refresh();

signals:
    void proposeRequested(const ChatServer::Settings &server, const QString &about);
    void runRequested(const QList<int> &frames);
    void pauseRequested();
    void acceptImageRequested();
    void nextRequested();

protected:
    void showEvent(QShowEvent *event) override;

private:
    QStringList ticked(const QListWidget *list) const;
    void addClass(QListWidget *list, const QString &name, bool on, int images = 0, int of = 0);
    void askForClass(QListWidget *list);
    void fillPlaces();
    void updateState();
    void restore();
    void keep() const;

    Project &m_project;
    QLineEdit *m_about;
    QPushButton *m_propose;
    QListWidget *m_classes;
    QListWidget *m_scenes;
    QCheckBox *m_objects;
    QCheckBox *m_outlines;
    QCheckBox *m_tracks;
    QCheckBox *m_words;
    QCheckBox *m_captions;
    QCheckBox *m_questions;
    QSpinBox *m_questionCount;
    QCheckBox *m_imageClasses;
    QCheckBox *m_english;
    QCheckBox *m_hindi;
    QComboBox *m_finder;
    QLabel *m_finderWhy;
    QDoubleSpinBox *m_score;
    QComboBox *m_place;
    QLabel *m_placeNote;
    ServerChooser *m_server;
    QCheckBox *m_onlyUnlabelled;
    QPushButton *m_try;
    QPushButton *m_all;
    QPushButton *m_pause;
    QPushButton *m_accept;
    QPushButton *m_next;
    QProgressBar *m_progress;
    QLabel *m_state;
    bool m_running = false;
    bool m_tried = false;                      // the plan that is set was tried on a few
    QSet<int> m_finished;                      // of this plan
    QString m_triedPlan;
    bool m_finderChosen = false;               // by the user, not by advice

public:
    void noteFinished(const QList<int> &frames);
};

#endif // SUGGESTDIALOG_H
