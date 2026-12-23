#ifndef DRAFTSDIALOG_H
#define DRAFTSDIALOG_H

#include "../ai/draftwriter.h"

#include <QDialog>

class ChatServer;
class Project;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QRadioButton;
class QSpinBox;

// AI > Write Drafts: what an AI model should write about the images, which model on
// which server, and how far it is. Stays open beside the main window; the work goes
// on when it is closed.
class DraftsDialog : public QDialog
{
    Q_OBJECT
public:
    DraftsDialog(Project *project, DraftWriter *writer, QWidget *parent = nullptr);

    // Fills in what the project knows: classes, the number of images.
    void refresh();

    DraftWriter::Options options() const;
    ChatServer::Settings server() const;
    QList<int> frames() const;

signals:
    // Text being typed in the main window must be stored before a run starts.
    void aboutToStart();
    void nextDraftRequested();
    void classAdded();          // for text, when there was none

protected:
    void showEvent(QShowEvent *event) override;

private:
    void fitHeight();
    void restoreChoices();
    void saveChoices() const;
    void updateEnabled();
    void updateModels();
    void start();
    void showProgress();
    void showFinished();

    Project *m_project;
    DraftWriter *m_writer;
    ChatServer *m_server;
    bool m_askedForModels = false;

    QCheckBox *m_captions;
    QCheckBox *m_questions;
    QSpinBox *m_questionCount;
    QCheckBox *m_phrases;
    QCheckBox *m_words;
    QComboBox *m_wordsBy;
    QCheckBox *m_wordShapes;
    QComboBox *m_wordClass;
    QCheckBox *m_english;
    QCheckBox *m_hindi;
    QLineEdit *m_about;
    QCheckBox *m_useLabels;

    QWidget *m_serverBox;
    QLineEdit *m_url;
    QPushButton *m_connect;
    QComboBox *m_model;
    QSpinBox *m_atOnce;
    QLabel *m_serverState;

    QRadioButton *m_thisImage;
    QRadioButton *m_allImages;
    QCheckBox *m_onlyMissing;

    QProgressBar *m_progress;
    QLabel *m_state;
    QPlainTextEdit *m_problems;
    QPushButton *m_start;
    QPushButton *m_stop;
    QPushButton *m_next;
};

#endif // DRAFTSDIALOG_H
