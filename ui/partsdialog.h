#ifndef PARTSDIALOG_H
#define PARTSDIALOG_H

#include "../remote/remotecomputer.h"
#include "../remote/remoteparts.h"

#include <QDialog>
#include <QJsonObject>

#include <functional>

class QLabel;
class QProgressBar;
class QPushButton;
class QTimer;
class QTreeWidget;

// What another computer has and lacks for PicAnnotate's work, as one list: ticks, sizes, and
// one button that installs what is ticked. What needs a password there is done in a terminal.
//
// The installing goes on there when this window is closed; opened again, it shows how far it is.
class PartsDialog : public QDialog
{
    Q_OBJECT
public:
    // `known`: what was just found out about it, to be shown at once.
    explicit PartsDialog(const RemoteComputer &computer, const QJsonObject &known = {}, QWidget *parent = nullptr);
    ~PartsDialog() override;

    void look();
    void install();
    QStringList ticked() const;

    // For tests: gets the command instead of a terminal.
    static std::function<bool(const RemoteComputer &computer, const QString &command, QString *error)> s_terminal;

private:
    void fill(const QJsonObject &answer);
    void updateButtons();
    void say(const QString &text, bool good = true);
    void begin(const QStringList &here, bool again);
    void ask();                      // how far it is
    void over(const QJsonObject &results);
    void openTerminal(const QStringList &ids, int port);
    // Gives the other computer the internet of this one again, when it installs through it and
    // nobody does that at the moment.
    void leadAgain(const QJsonObject &answer);

    RemoteComputer m_computer;
    QJsonObject m_answer;
    QVector<RemoteParts::Part> m_parts;
    bool m_looking = false, m_running = false;
    bool m_through = false;          // what is installed comes through this computer
    int m_lost = 0;                  // questions in a row that nobody answered
    QString m_wrong;                 // what failed, to be read after looking again

    QTreeWidget *m_list;
    QLabel *m_intro, *m_about, *m_sum, *m_state;
    QProgressBar *m_progress;
    QPushButton *m_install, *m_again, *m_python, *m_stop, *m_close;
    QTimer *m_timer;
};

#endif // PARTSDIALOG_H
