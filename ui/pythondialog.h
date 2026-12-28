#ifndef PYTHONDIALOG_H
#define PYTHONDIALOG_H

#include <QDialog>
#include <QJsonObject>
#include <QString>

#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;

// The Pythons of this computer or of another one: which there are, what each lacks for a
// training, and which one trainings use. Those of the usual places are there at once; a button
// goes through all drives. What an environment lacks can be put into it, after asking.
class PythonDialog : public QDialog
{
    Q_OBJECT
public:
    // `computerId`: "" for this computer.
    PythonDialog(const QString &computerId, bool detectors, QWidget *parent = nullptr);

    bool hasChanged() const { return m_changed; }     // another one was chosen, or something installed
    void use();
    void install();

    // For tests: answers instead of a person that is asked.
    static std::function<bool(const QString &question)> s_answer;
    static std::function<QString()> s_path;

private:
    void ask(const QJsonObject &question, const std::function<void(const QJsonObject &, const QString &)> &done, int ms = 60000);
    void look();
    void fill();
    void showChosen();       // buttons and the line below for the one that is marked
    void say(const QString &text, bool good = true);
    void byPath();
    QJsonObject current() const;
    bool detectors() const;
    QString part() const;

    QString m_computer, m_name;
    QJsonObject m_answer;
    bool m_changed = false, m_waiting = false;
    bool m_wasSearching = false, m_wasInstalling = false;

    QComboBox *m_kind;
    QTreeWidget *m_list;
    QCheckBox *m_all;
    QLabel *m_about, *m_state;
    QPushButton *m_search, *m_path, *m_install, *m_use;
    QTimer *m_timer;
};

#endif // PYTHONDIALOG_H
