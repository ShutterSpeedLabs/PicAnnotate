#ifndef COMMANDFINDER_H
#define COMMANDFINDER_H

#include <QDialog>

class ActionRegistry;
class QAction;
class QLineEdit;
class QListWidget;

// Every command by its name: type a part of it, or of what it does, and press Enter.
class CommandFinder : public QDialog
{
    Q_OBJECT
public:
    CommandFinder(const ActionRegistry *registry, QWidget *parent = nullptr);

    // What was chosen; nothing when it was closed without.
    QAction *chosen() const { return m_chosen; }

    // How well a command fits what was typed; 0: not at all. Every word has to be somewhere.
    static int fits(const QString &typed, const QString &name, const QString &category, const QString &explanation);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void search(const QString &typed);
    void take();

    const ActionRegistry *m_registry;
    QLineEdit *m_typed;
    QListWidget *m_list;
    QAction *m_chosen = nullptr;
};

#endif // COMMANDFINDER_H
