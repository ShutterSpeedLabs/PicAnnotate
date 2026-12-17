#ifndef SHORTCUTSDIALOG_H
#define SHORTCUTSDIALOG_H

#include <QDialog>
#include <QHash>
#include <QKeySequence>
#include <QList>

class ActionRegistry;
class QAction;
class QKeySequenceEdit;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

// Lists every registered command by category and lets the user change, clear or
// reset its shortcut. Changes are held until OK, so Cancel really cancels, and a
// shortcut already used by another command is pointed out rather than refused.
class ShortcutsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit ShortcutsDialog(ActionRegistry *registry, QWidget *parent = nullptr);

    void accept() override;

private:
    void populate();
    void applyFilter(const QString &text);
    void onCurrentItemChanged();
    void setPending(QAction *action, const QList<QKeySequence> &shortcuts);
    QList<QKeySequence> shortcutsOf(QAction *action) const;
    void updateRow(QTreeWidgetItem *item);
    void updateConflictNote();

    ActionRegistry *m_registry;
    QTreeWidget *m_tree;
    QLineEdit *m_filter;
    QKeySequenceEdit *m_editor;
    QPushButton *m_clear;
    QPushButton *m_resetOne;
    QLabel *m_conflict;
    QHash<QAction *, QList<QKeySequence>> m_pending;
    QHash<QAction *, QTreeWidgetItem *> m_rows;
    bool m_resetAll = false;
    bool m_updating = false;
};

#endif // SHORTCUTSDIALOG_H
