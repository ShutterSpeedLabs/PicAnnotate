#include "commandfinder.h"

#include "actionregistry.h"

#include <QAction>
#include <QCoreApplication>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QVBoxLayout>

#include <algorithm>

CommandFinder::CommandFinder(const ActionRegistry *registry, QWidget *parent)
    : QDialog(parent)
    , m_registry(registry)
    , m_typed(new QLineEdit(this))
    , m_list(new QListWidget(this))
{
    setWindowTitle(tr("Find a Command"));
    m_typed->setObjectName(QStringLiteral("findCommand"));
    m_typed->setPlaceholderText(tr("For example: track, export, zoom"));
    m_typed->setClearButtonEnabled(true);
    m_typed->installEventFilter(this);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_typed);
    layout->addWidget(m_list);
    resize(520, 420);
    connect(m_typed, &QLineEdit::textChanged, this, &CommandFinder::search);
    connect(m_typed, &QLineEdit::returnPressed, this, &CommandFinder::take);
    connect(m_list, &QListWidget::itemActivated, this, &CommandFinder::take);
    search(QString());
}

int CommandFinder::fits(const QString &typed, const QString &name, const QString &category, const QString &explanation)
{
    const QStringList words = typed.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    int points = 1;
    for (const QString &word : words) {
        const qsizetype at = name.indexOf(word, 0, Qt::CaseInsensitive);
        if (at == 0)
            points += 40;
        else if (at > 0)
            points += name.at(at - 1).isLetterOrNumber() ? 10 : 25;     // the beginning of a word counts more
        else if (category.contains(word, Qt::CaseInsensitive))
            points += 6;
        else if (explanation.contains(word, Qt::CaseInsensitive))
            points += 3;
        else
            return 0;
    }
    return points;
}

void CommandFinder::search(const QString &typed)
{
    struct Hit { int points; const ActionRegistry::Entry *entry; };
    QVector<Hit> hits;
    for (const ActionRegistry::Entry &entry : m_registry->entries()) {
        if (const int points = fits(typed, entry.name, entry.category, entry.explanation))
            hits.append({points, &entry});
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Hit &a, const Hit &b) { return a.points > b.points; });
    m_list->clear();
    for (const Hit &hit : std::as_const(hits)) {
        QAction *action = hit.entry->action;
        const QString keys = action->shortcut().toString(QKeySequence::NativeText);
        auto *item = new QListWidgetItem(action->icon(), keys.isEmpty() ? QStringLiteral("%1    %2").arg(hit.entry->name, hit.entry->category)
                                                                        : QStringLiteral("%1    %2    %3").arg(hit.entry->name, hit.entry->category, keys), m_list);
        item->setToolTip(hit.entry->explanation);
        item->setData(Qt::UserRole, QVariant::fromValue(static_cast<QObject *>(action)));
        // Shown all the same: it is there, only not now.
        if (!action->isEnabled())
            item->setForeground(palette().color(QPalette::Disabled, QPalette::Text));
    }
    m_list->setCurrentRow(0);
}

void CommandFinder::take()
{
    const QListWidgetItem *item = m_list->currentItem();
    auto *action = item ? qobject_cast<QAction *>(item->data(Qt::UserRole).value<QObject *>()) : nullptr;
    if (!action || !action->isEnabled())
        return;
    m_chosen = action;
    accept();
}

bool CommandFinder::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_typed && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_PageUp || key == Qt::Key_PageDown) {
            QCoreApplication::sendEvent(m_list, event);
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}
