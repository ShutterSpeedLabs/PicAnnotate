#include "shortcutsdialog.h"

#include "actionregistry.h"

#include <QAction>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

ShortcutsDialog::ShortcutsDialog(ActionRegistry *registry, QWidget *parent)
    : QDialog(parent)
    , m_registry(registry)
    , m_tree(new QTreeWidget(this))
    , m_filter(new QLineEdit(this))
    , m_editor(new QKeySequenceEdit(this))
    , m_clear(new QPushButton(tr("Clear"), this))
    , m_resetOne(new QPushButton(tr("Reset to Default"), this))
    , m_conflict(new QLabel(this))
{
    setWindowTitle(tr("Keyboard Shortcuts"));
    resize(560, 620);

    m_filter->setPlaceholderText(tr("Filter by command or shortcut"));
    m_filter->setClearButtonEnabled(true);

    m_tree->setColumnCount(2);
    m_tree->setHeaderLabels({tr("Command"), tr("Shortcut")});
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tree->setRootIsDecorated(true);
    m_tree->setUniformRowHeights(true);

    // One key combination per command keeps the editor simple; a command whose
    // defaults have two (Redo: Ctrl+Y and Ctrl+Shift+Z) keeps both until edited.
    m_editor->setMaximumSequenceLength(1);
    m_conflict->setWordWrap(true);
    m_conflict->setStyleSheet(QStringLiteral("color: #F0B95A;"));

    auto *editRow = new QHBoxLayout;
    editRow->addWidget(new QLabel(tr("Shortcut:"), this));
    editRow->addWidget(m_editor, 1);
    editRow->addWidget(m_clear);
    editRow->addWidget(m_resetOne);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    QPushButton *resetAll = buttons->addButton(tr("Reset All"), QDialogButtonBox::ResetRole);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_filter);
    layout->addWidget(m_tree, 1);
    layout->addLayout(editRow);
    layout->addWidget(m_conflict);
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &ShortcutsDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_filter, &QLineEdit::textChanged, this, &ShortcutsDialog::applyFilter);
    connect(m_tree, &QTreeWidget::currentItemChanged, this, &ShortcutsDialog::onCurrentItemChanged);
    connect(m_editor, &QKeySequenceEdit::keySequenceChanged, this,
            [this](const QKeySequence &sequence) {
                if (m_updating)
                    return;
                QTreeWidgetItem *item = m_tree->currentItem();
                auto *action = item ? item->data(0, Qt::UserRole).value<QAction *>() : nullptr;
                if (action)
                    setPending(action, sequence.isEmpty() ? QList<QKeySequence>()
                                                          : QList<QKeySequence>{sequence});
            });
    connect(m_clear, &QPushButton::clicked, this, [this] {
        QTreeWidgetItem *item = m_tree->currentItem();
        if (auto *action = item ? item->data(0, Qt::UserRole).value<QAction *>() : nullptr)
            setPending(action, {});
    });
    connect(m_resetOne, &QPushButton::clicked, this, [this] {
        QTreeWidgetItem *item = m_tree->currentItem();
        auto *action = item ? item->data(0, Qt::UserRole).value<QAction *>() : nullptr;
        if (const ActionRegistry::Entry *entry = action ? m_registry->entryFor(action) : nullptr)
            setPending(action, entry->defaults);
    });
    connect(resetAll, &QPushButton::clicked, this, [this] {
        m_resetAll = true;
        m_pending.clear();
        for (const ActionRegistry::Entry &entry : m_registry->entries())
            m_pending.insert(entry.action, entry.defaults);
        for (QTreeWidgetItem *item : std::as_const(m_rows))
            updateRow(item);
        onCurrentItemChanged();
    });

    populate();
    onCurrentItemChanged();
}

void ShortcutsDialog::populate()
{
    QHash<QString, QTreeWidgetItem *> categories;
    for (const ActionRegistry::Entry &entry : m_registry->entries()) {
        QTreeWidgetItem *parent = categories.value(entry.category);
        if (!parent) {
            parent = new QTreeWidgetItem(m_tree, {entry.category});
            parent->setFlags(Qt::ItemIsEnabled);
            QFont font = parent->font(0);
            font.setBold(true);
            parent->setFont(0, font);
            parent->setExpanded(true);
            categories.insert(entry.category, parent);
        }
        auto *item = new QTreeWidgetItem(parent);
        item->setText(0, ActionRegistry::plainText(entry.action));
        item->setIcon(0, entry.action->icon());
        item->setData(0, Qt::UserRole, QVariant::fromValue(entry.action));
        m_rows.insert(entry.action, item);
        updateRow(item);
    }
}

QList<QKeySequence> ShortcutsDialog::shortcutsOf(QAction *action) const
{
    return m_pending.contains(action) ? m_pending.value(action) : action->shortcuts();
}

void ShortcutsDialog::updateRow(QTreeWidgetItem *item)
{
    auto *action = item->data(0, Qt::UserRole).value<QAction *>();
    if (!action)
        return;
    QStringList texts;
    for (const QKeySequence &sequence : shortcutsOf(action))
        texts << sequence.toString(QKeySequence::NativeText);
    item->setText(1, texts.join(QStringLiteral(", ")));

    const ActionRegistry::Entry *entry = m_registry->entryFor(action);
    QFont font = item->font(1);
    font.setItalic(entry && shortcutsOf(action) != entry->defaults);
    item->setFont(1, font);
}

void ShortcutsDialog::setPending(QAction *action, const QList<QKeySequence> &shortcuts)
{
    m_pending.insert(action, shortcuts);
    if (QTreeWidgetItem *item = m_rows.value(action))
        updateRow(item);
    m_updating = true;
    m_editor->setKeySequence(shortcuts.value(0));
    m_updating = false;
    updateConflictNote();
}

void ShortcutsDialog::onCurrentItemChanged()
{
    QTreeWidgetItem *item = m_tree->currentItem();
    auto *action = item ? item->data(0, Qt::UserRole).value<QAction *>() : nullptr;
    m_editor->setEnabled(action);
    m_clear->setEnabled(action);
    m_resetOne->setEnabled(action);
    m_updating = true;
    m_editor->setKeySequence(action ? shortcutsOf(action).value(0) : QKeySequence());
    m_updating = false;
    updateConflictNote();
}

void ShortcutsDialog::updateConflictNote()
{
    QTreeWidgetItem *item = m_tree->currentItem();
    auto *action = item ? item->data(0, Qt::UserRole).value<QAction *>() : nullptr;
    QStringList clashes;
    if (action) {
        for (const QKeySequence &sequence : shortcutsOf(action)) {
            for (const ActionRegistry::Entry &entry : m_registry->entries()) {
                if (entry.action != action && shortcutsOf(entry.action).contains(sequence)) {
                    clashes << tr("%1 is also used by “%2”.")
                                   .arg(sequence.toString(QKeySequence::NativeText),
                                        ActionRegistry::plainText(entry.action));
                }
            }
        }
    }
    m_conflict->setText(clashes.join(QLatin1Char(' ')));
    m_conflict->setVisible(!clashes.isEmpty());
}

void ShortcutsDialog::applyFilter(const QString &text)
{
    const QString needle = text.trimmed();
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *category = m_tree->topLevelItem(i);
        int shown = 0;
        for (int j = 0; j < category->childCount(); ++j) {
            QTreeWidgetItem *row = category->child(j);
            const bool match = needle.isEmpty() || row->text(0).contains(needle, Qt::CaseInsensitive)
                               || row->text(1).contains(needle, Qt::CaseInsensitive);
            row->setHidden(!match);
            shown += match ? 1 : 0;
        }
        category->setHidden(shown == 0);
    }
}

void ShortcutsDialog::accept()
{
    if (m_resetAll)
        m_registry->resetAll();
    for (auto it = m_pending.constBegin(); it != m_pending.constEnd(); ++it)
        m_registry->setShortcuts(it.key(), it.value());
    QDialog::accept();
}
