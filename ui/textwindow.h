#ifndef TEXTWINDOW_H
#define TEXTWINDOW_H

#include "../ai/textquestions.h"
#include "../core/textproject.h"
#include "../io/textexport.h"

#include <QDialog>
#include <QMainWindow>

class QAction;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QRadioButton;
class QSpinBox;
class QTableWidget;
class QUndoStack;
class ServerChooser;

// What is to be suggested, for which texts, and by which model.
class SuggestQuestionsDialog : public QDialog
{
    Q_OBJECT
public:
    SuggestQuestionsDialog(int texts, bool hasCurrent, QWidget *parent = nullptr);
    TextQuestionRun::Options options() const;
    ChatServer::Settings server() const;
    bool onlyThis() const;
    void accept() override;

private:
    void check();

    QSpinBox *m_count;
    QCheckBox *m_english;
    QCheckBox *m_hindi;
    QLineEdit *m_about;
    QRadioButton *m_this;
    QRadioButton *m_all;
    QCheckBox *m_onlyMissing;
    ServerChooser *m_chooser;
    QLabel *m_why;
    QPushButton *m_start;
};

// Questions with answers about a folder of texts: a window and a project of its own, beside
// those of images and of recordings. A model suggests them; somebody checks and corrects them.
class TextWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit TextWindow(QWidget *parent = nullptr);
    ~TextWindow() override;

    bool openFolder(const QString &folder);
    bool openProject(const QString &file);
    bool save(const QString &file = QString());

    // For agents: nothing is asked.
    void take(const TextProject &project, const QString &file);
    void setFile(int index, const TextFile &after, const QString &what) { changeAt(index, after, what); }
    IoReport exportTo(TextExport::Format format, const TextExport::Options &options) const { return TextExport::save(m_project, format, options); }
    bool suggest(const QList<int> &files, const TextQuestionRun::Options &options, const ChatServer::Settings &server, QString *error);
    const TextQuestionRun &run() const { return *m_run; }

    const TextProject &project() const { return m_project; }
    QString projectFile() const { return m_file; }
    bool hasUnsaved() const;
    void goTo(int index);
    int current() const { return m_at; }

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    void setupActions();
    void opened(const TextProject &project, const QString &file);
    void fillFiles();
    void refresh();
    void showPair();
    void takePair();                // what was typed, into the project
    void changeAt(int index, const TextFile &after, const QString &what);
    void addPair();
    void removePair();
    void accept(bool all);
    void nextDraft();
    void askForSuggestions();
    void takeSuggested(int file, const QVector<TextPair> &pairs);
    void runEnded();
    void exportPairs();
    bool mayClose();
    void say(const QString &text);
    int pairRow() const;

    TextProject m_project;
    QString m_file;
    int m_at = -1;
    QString m_pair;                 // id of the one in the editor
    bool m_filling = false;
    QUndoStack *m_undo;
    TextQuestionRun *m_run;

    QListWidget *m_files;
    QPlainTextEdit *m_text;
    QTableWidget *m_pairs;
    QWidget *m_editor;
    QPlainTextEdit *m_question;
    QPlainTextEdit *m_answer;
    QComboBox *m_language;
    QLabel *m_origin;
    QCheckBox *m_done;
    QProgressBar *m_progress;
    QPushButton *m_stop;
    QLabel *m_state;
    QAction *m_suggest = nullptr;
    QAction *m_accept = nullptr;
    QAction *m_acceptAll = nullptr;
    QAction *m_remove = nullptr;
};

#endif // TEXTWINDOW_H
