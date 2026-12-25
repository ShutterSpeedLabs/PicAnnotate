#include "actionregistry.h"

#include <QAction>
#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QRegularExpression>
#include <QSettings>

ActionRegistry::ActionRegistry(QObject *parent)
    : QObject(parent)
{
}

void ActionRegistry::add(QAction *action, const QString &category,
                         const QList<QKeySequence> &defaults, const QString &iconName,
                         bool shortcutInToolTip)
{
    Q_ASSERT(action && !action->objectName().isEmpty());
    if (!action || entryFor(action))
        return;

    Entry entry;
    entry.action = action;
    entry.name = plainText(action);
    entry.category = category;
    entry.defaults = defaults;
    entry.shortcutInToolTip = shortcutInToolTip;
    // Without one of its own an action gives its text as tooltip.
    if (const QString tip = action->toolTip(); tip != entry.name && tip != action->text())
        entry.explanation = tip;
    m_entries.append(entry);

    if (!iconName.isEmpty())
        action->setIcon(icon(iconName));
    action->setShortcuts(defaults);
    refreshToolTip(action);
}

const ActionRegistry::Entry *ActionRegistry::entryFor(const QAction *action) const
{
    for (const Entry &entry : m_entries) {
        if (entry.action == action)
            return &entry;
    }
    return nullptr;
}

QString ActionRegistry::settingsKey(const QAction *action)
{
    return QStringLiteral("shortcuts/") + action->objectName();
}

void ActionRegistry::applySaved()
{
    QSettings settings;
    for (const Entry &entry : m_entries) {
        const QString key = settingsKey(entry.action);
        if (!settings.contains(key))
            continue;
        // An empty string is a deliberate "no shortcut", distinct from a missing
        // key, which means "use the defaults".
        entry.action->setShortcuts(QKeySequence::listFromString(settings.value(key).toString(),
                                                                QKeySequence::PortableText));
        refreshToolTip(entry.action);
    }
}

void ActionRegistry::setShortcuts(QAction *action, const QList<QKeySequence> &shortcuts)
{
    const Entry *entry = entryFor(action);
    if (!entry)
        return;

    QList<QKeySequence> cleaned;
    for (const QKeySequence &sequence : shortcuts) {
        if (!sequence.isEmpty() && !cleaned.contains(sequence))
            cleaned.append(sequence);
    }

    action->setShortcuts(cleaned);
    QSettings settings;
    if (cleaned == entry->defaults)
        settings.remove(settingsKey(action));
    else
        settings.setValue(settingsKey(action),
                          QKeySequence::listToString(cleaned, QKeySequence::PortableText));
    refreshToolTip(action);
}

void ActionRegistry::resetAll()
{
    QSettings settings;
    settings.remove(QStringLiteral("shortcuts"));
    for (const Entry &entry : m_entries) {
        entry.action->setShortcuts(entry.defaults);
        refreshToolTip(entry.action);
    }
}

void ActionRegistry::refreshToolTip(QAction *action) const
{
    const Entry *entry = entryFor(action);
    if (!entry || !entry->shortcutInToolTip)
        return;

    const QString text = plainText(action);
    const QKeySequence shortcut = action->shortcut();
    QString tip = shortcut.isEmpty() ? text
                                     : QStringLiteral("%1 (%2)").arg(
                                           text, shortcut.toString(QKeySequence::NativeText));
    if (!entry->explanation.isEmpty())
        tip += QLatin1Char('\n') + entry->explanation;
    action->setToolTip(tip);
}

QIcon ActionRegistry::icon(const QString &name)
{
    return QIcon(QStringLiteral(":/icons/%1.svg").arg(name));
}

QIcon ActionRegistry::tintedIcon(const QString &name, const QColor &color)
{
    QIcon tinted;
    for (const int size : {16, 32}) {
        QPixmap pixmap = icon(name).pixmap(size, size);
        if (pixmap.isNull())
            continue;
        QPainter painter(&pixmap);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(pixmap.rect(), color);
        painter.end();
        tinted.addPixmap(pixmap);
    }
    return tinted;
}

QString ActionRegistry::plainText(const QAction *action)
{
    QString text = action->text();
    text.remove(QRegularExpression(QStringLiteral("&(?!&)")));
    if (text.endsWith(QStringLiteral("...")))
        text.chop(3);
    else if (text.endsWith(QChar(0x2026)))
        text.chop(1);
    return text;
}
