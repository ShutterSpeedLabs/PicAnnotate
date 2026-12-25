#include "versionsdialog.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

VersionsDialog::VersionsDialog(QWidget *parent)
    : QDialog(parent)
    , m_table(new QTableWidget(0, 5, this))
    , m_note(new QLabel(this))
    , m_compare(new QPushButton(tr("Compare with Now"), this))
    , m_restore(new QPushButton(tr("Go Back to It..."), this))
    , m_export(new QPushButton(tr("Export It..."), this))
    , m_images(new QPushButton(tr("Check Images"), this))
    , m_remove(new QPushButton(tr("Delete"), this))
{
    setWindowTitle(tr("Versions"));
    setObjectName(QStringLiteral("versionsDialog"));
    auto *intro = new QLabel(tr("A version keeps the labels, classes and settings as they are now, under a name: what a model was trained on, or how it was "
                                "before a large change. Images are not copied; a fingerprint of each shows later whether it is still the same."), this);
    intro->setWordWrap(true);
    m_table->setObjectName(QStringLiteral("versionsTable"));
    m_table->setHorizontalHeaderLabels({tr("Name"), tr("When"), tr("Images"), tr("Labelled"), tr("Objects")});
    m_table->verticalHeader()->hide();
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_note->setWordWrap(true);
    m_note->setObjectName(QStringLiteral("versionsNote"));
    auto *save = new QPushButton(tr("Save a Version..."), this);
    save->setObjectName(QStringLiteral("versionsSave"));
    m_compare->setObjectName(QStringLiteral("versionsCompare"));
    m_restore->setObjectName(QStringLiteral("versionsRestore"));
    m_export->setObjectName(QStringLiteral("versionsExport"));
    m_images->setObjectName(QStringLiteral("versionsImages"));
    m_remove->setObjectName(QStringLiteral("versionsRemove"));
    m_compare->setToolTip(tr("Every label that is different now, and how to take it back"));
    m_restore->setToolTip(tr("The labels are as they were then. How they are now is kept as a version first."));
    m_images->setToolTip(tr("Whether the image files are still those that were labelled"));
    auto *buttons = new QHBoxLayout;
    for (QPushButton *button : {save, m_compare, m_restore, m_export, m_images, m_remove}) {
        button->setAutoDefault(false);
        buttons->addWidget(button);
    }
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addWidget(m_table, 1);
    layout->addWidget(m_note);
    layout->addLayout(buttons);
    resize(720, 420);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &VersionsDialog::updateButtons);
    connect(save, &QPushButton::clicked, this, &VersionsDialog::saveRequested);
    connect(m_compare, &QPushButton::clicked, this, [this] { emit compareRequested(current()); });
    connect(m_restore, &QPushButton::clicked, this, [this] { emit restoreRequested(current()); });
    connect(m_export, &QPushButton::clicked, this, [this] { emit exportRequested(current()); });
    connect(m_images, &QPushButton::clicked, this, [this] { emit imagesRequested(current()); });
    connect(m_remove, &QPushButton::clicked, this, [this] { emit removeRequested(current()); });
    updateButtons();
}

void VersionsDialog::setProjectFile(const QString &path)
{
    const QString before = current().id;
    m_versions = ProjectVersions::list(path);
    m_table->setRowCount(int(m_versions.size()));
    int chosen = m_versions.isEmpty() ? -1 : 0;
    for (int row = 0; row < m_versions.size(); ++row) {
        const ProjectVersion &one = m_versions.at(row);
        const QStringList cells{one.name, QLocale().toString(one.when, QLocale::ShortFormat), QString::number(one.images), QString::number(one.labelled), QString::number(one.objects)};
        for (int column = 0; column < cells.size(); ++column) {
            auto *item = new QTableWidgetItem(cells.at(column));
            if (column >= 2)
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            if (column == 0)
                item->setToolTip(one.note);
            m_table->setItem(row, column, item);
        }
        if (one.id == before)
            chosen = row;
    }
    if (chosen >= 0)
        m_table->selectRow(chosen);
    updateButtons();
}

ProjectVersion VersionsDialog::current() const
{
    return m_versions.value(m_table->currentRow());
}

void VersionsDialog::setNote(const QString &text)
{
    m_note->setText(text);
}

void VersionsDialog::updateButtons()
{
    const ProjectVersion one = current();
    for (QPushButton *button : {m_compare, m_restore, m_export, m_images, m_remove})
        button->setEnabled(!one.id.isEmpty());
    m_note->setText(one.note);      // also when it has none: that of another version says nothing here
}
