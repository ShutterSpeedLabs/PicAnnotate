#ifndef ACTIONREGISTRY_H
#define ACTIONREGISTRY_H

#include <QKeySequence>
#include <QList>
#include <QObject>
#include <QString>
#include <QVector>

class QAction;
class QColor;
class QIcon;

// Every user-facing command with its category, icon and default shortcuts.
//
// One table feeds the shortcut editor, the tooltips and the saved overrides,
// so a shortcut is defined in exactly one place. Overrides are stored per
// action object name under "shortcuts/"; an action without an override uses
// its defaults, so new defaults reach users who never customised that action.
class ActionRegistry : public QObject
{
    Q_OBJECT
public:
    struct Entry
    {
        QAction *action = nullptr;
        QString name;   // as registered; Undo's own text goes on to name the edit
        QString category;
        QList<QKeySequence> defaults;
        QString explanation;   // its tooltip when it was registered: what the command does
        bool shortcutInToolTip = true;
    };

    explicit ActionRegistry(QObject *parent = nullptr);

    // The action needs an objectName: it is the key its override is saved under.
    void add(QAction *action, const QString &category, const QList<QKeySequence> &defaults,
             const QString &iconName = QString(), bool shortcutInToolTip = true);

    const QVector<Entry> &entries() const { return m_entries; }
    const Entry *entryFor(const QAction *action) const;

    // Applies saved overrides on top of the defaults.
    void applySaved();

    // Sets and saves an action's shortcuts. Setting the defaults back removes
    // the override.
    void setShortcuts(QAction *action, const QList<QKeySequence> &shortcuts);
    void resetAll();

    // Rewrites an action's tooltip as "Text (Shortcut)", with what the command
    // does on a line of its own below it. Callers that set a
    // tooltip of their own (a disabled tool's reason) call this to restore it.
    void refreshToolTip(QAction *action) const;

    // A bundled icon by Lucide name, e.g. "save".
    static QIcon icon(const QString &name);

    // The same icon drawn in another colour, for status marks.
    static QIcon tintedIcon(const QString &name, const QColor &color);

    // Plain action text: no mnemonic ampersands, no trailing "...".
    static QString plainText(const QAction *action);

private:
    static QString settingsKey(const QAction *action);

    QVector<Entry> m_entries;
};

#endif // ACTIONREGISTRY_H
