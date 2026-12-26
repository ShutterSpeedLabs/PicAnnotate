#ifndef COMPUTERSDIALOG_H
#define COMPUTERSDIALOG_H

#include "../remote/remotecomputer.h"
#include "../remote/remotesetup.h"

#include <QDialog>
#include <QJsonObject>

#include <atomic>
#include <functional>
#include <memory>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
class QSpinBox;

// The user's other computers: how they are reached, whether PicAnnotate is there, and which
// of them does the heavy work. See docs/REMOTE.md.
//
// Everything that is done there takes seconds or minutes and runs on a thread of its own;
// the window shows how far it is and can end it.
class ComputersDialog : public QDialog
{
    Q_OBJECT
public:
    explicit ComputersDialog(QWidget *parent = nullptr);
    ~ComputersDialog() override;

    void reject() override;     // not while something is going on there

    // For tests: gets what a terminal would be opened with.
    static std::function<bool(const RemoteComputer &computer, bool allowKey, QString *error)> s_terminal;

private:
    struct Outcome
    {
        bool ok = false;
        QString error, code;
        RemoteComputer computer;
        QJsonObject about;       // what the helper says of its computer
    };
    using Work = std::function<Outcome(const RemoteSetup::Progress &)>;

    void fill(const QString &chosen);
    void showComputer(const RemoteComputer &computer);
    RemoteComputer entered() const;
    bool keep();                 // takes over what was typed; false when it cannot be right
    void showState(const QString &text, bool good);
    void showAbout(const QJsonObject &about);
    void updateButtons();
    void fillPlaces();

    void run(const QString &text, const Work &work, const std::function<void(const Outcome &)> &done);
    void test();
    void setUp();
    void send(const QString &package);
    void choosePackage(const QString &why);
    void takeAway();
    void lookForParts();         // opens the list when something is missing that is new
    void showParts(const QJsonObject &known);
    void byHand(bool allowKey);
    static Outcome lookAt(RemoteComputer computer);

    RemoteComputer m_current;
    QJsonObject m_about;
    bool m_filling = false;
    std::shared_ptr<std::atomic_bool> m_cancelled;     // set while something goes on

    QListWidget *m_list;
    QPushButton *m_add, *m_remove;
    QWidget *m_details;
    QLineEdit *m_name, *m_host, *m_user, *m_key;
    QSpinBox *m_port;
    QLabel *m_state, *m_facts;
    QProgressBar *m_progress;
    QPushButton *m_test, *m_setUp, *m_hand, *m_allow, *m_parts, *m_takeAway, *m_cancel;
    QComboBox *m_place;
};

#endif // COMPUTERSDIALOG_H
