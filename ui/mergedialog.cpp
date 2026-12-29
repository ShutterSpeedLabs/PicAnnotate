#include "mergedialog.h"

#include "progressrunner.h"
#include "recentpaths.h"
#include "filechooser.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

MergeDialog::MergeDialog(QWidget *parent)
    : QDialog(parent)
    , m_table(new QTableWidget(0, 4, this))
    , m_classes(new QTableWidget(0, 3, this))
    , m_doubles(new QComboBox(this))
    , m_onlyLabelled(new QCheckBox(tr("Leave out images that nobody has labelled"), this))
    , m_link(new QCheckBox(tr("Link the images instead of copying them"), this))
    , m_folder(new QLineEdit(this))
    , m_note(new QLabel(this))
    , m_merge(nullptr)
    , m_remove(new QPushButton(tr("Take Away"), this))
{
    setWindowTitle(tr("Merge Datasets"));
    setObjectName(QStringLiteral("mergeDialog"));
    auto *intro = new QLabel(tr("The images of all of them are put into a new folder, with one project for all labels. The datasets themselves stay as they are."), this);
    intro->setWordWrap(true);
    m_table->setObjectName(QStringLiteral("mergeSources"));
    m_classes->setObjectName(QStringLiteral("mergeClasses"));
    m_doubles->setObjectName(QStringLiteral("mergeDoubles"));
    m_folder->setObjectName(QStringLiteral("mergeFolder"));
    m_table->setHorizontalHeaderLabels({tr("Dataset or project"), tr("Images"), tr("Objects"), tr("Classes")});
    m_classes->setHorizontalHeaderLabels({tr("Class"), tr("In"), tr("Becomes")});
    for (QTableWidget *table : {m_table, m_classes}) {
        table->verticalHeader()->hide();
        table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
    }
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_classes->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_classes->setToolTip(tr("Classes with the same name on the right become one. An empty name leaves the objects of that class out."));
    m_doubles->addItem(tr("Keep one, with the labels of both"), int(DatasetMerge::Doubles::JoinLabels));
    m_doubles->addItem(tr("Keep the first one only"), int(DatasetMerge::Doubles::KeepFirst));
    m_doubles->addItem(tr("Keep both"), int(DatasetMerge::Doubles::Keep));
    m_doubles->setToolTip(tr("The same picture twice, one of them for training and one for validation, makes scores look better than they are"));
    m_link->setToolTip(tr("Saves the space of a second copy. The links are the same files as yours: do not edit the images there then."));
    m_note->setWordWrap(true);

    auto *project = new QPushButton(tr("Add a Project..."), this);
    auto *folder = new QPushButton(tr("Add a Folder..."), this);
    auto *choose = new QPushButton(tr("Choose..."), this);
    auto *add = new QHBoxLayout;
    add->addWidget(project);
    add->addWidget(folder);
    add->addWidget(m_remove);
    add->addStretch();
    auto *folderRow = new QHBoxLayout;
    folderRow->addWidget(m_folder, 1);
    folderRow->addWidget(choose);
    auto *form = new QFormLayout;
    form->addRow(tr("Images that are there twice:"), m_doubles);
    form->addRow(QString(), m_onlyLabelled);
    form->addRow(tr("New folder:"), folderRow);
    form->addRow(QString(), m_link);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_merge = buttons->button(QDialogButtonBox::Ok);
    m_merge->setText(tr("Merge"));
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addWidget(m_table, 1);
    layout->addLayout(add);
    layout->addWidget(m_classes, 2);
    layout->addLayout(form);
    layout->addWidget(m_note);
    layout->addWidget(buttons);
    resize(700, 640);

    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        takeNames();
        // Said here, where another one can be typed: merging refuses it as well, but only
        // after this window is gone with all that was chosen in it.
        const QDir root(this->folder());
        if (root.exists() && !root.isEmpty()) {
            m_note->setText(QStringLiteral("<span style='color:#f0b95a'>%1</span>").arg(tr("%1 is not empty. Choose a new folder for the merged dataset.").arg(QDir::toNativeSeparators(root.path())).toHtmlEscaped()));
            return;
        }
        takeNames();
        if (const QStringList part = DatasetMerge::labelledInPart(m_sources); !part.isEmpty()) {
            QMessageBox box(QMessageBox::Warning, windowTitle(), tr("Some classes are labelled in one part of the images only."), QMessageBox::Cancel, this);
            box.setObjectName(QStringLiteral("labelledInPart"));
            box.setInformativeText(part.mid(0, 6).join(QStringLiteral(".\n")) + QLatin1Char('.') + (part.size() > 6 ? QLatin1Char('\n') + tr("And %1 more.").arg(part.size() - 6) : QString())
                                   + QStringLiteral("\n\n")
                                   + tr("Where such objects are on the other images, a model learns that they are nothing. Label them there as well, for example with AI > Suggest Labels, "
                                        "or leave the class out: empty its name in the list."));
            QPushButton *all = box.addButton(tr("Merge All the Same"), QMessageBox::AcceptRole);
            box.exec();
            if (box.clickedButton() != all)
                return;
        }
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(project, &QPushButton::clicked, this, [this] {
        for (const QString &path : FileChooser::getOpenFileNames(this, tr("Add Projects or Label Files"), RecentPaths::dir(RecentPaths::Projects),
                                                                 tr("Projects and label files (*.json *.xml *.csv *.ndjson);;All files (*)")))
            addSource(path);
    });
    connect(folder, &QPushButton::clicked, this, [this] {
        const QString path = FileChooser::getExistingDirectory(this, tr("Add a Dataset's Folder"), RecentPaths::dir(RecentPaths::Datasets));
        if (!path.isEmpty())
            addSource(path);
    });
    connect(choose, &QPushButton::clicked, this, [this] {
        const QString path = FileChooser::getExistingDirectory(this, tr("Folder for the Merged Dataset"), RecentPaths::dir(RecentPaths::Datasets));
        if (!path.isEmpty())
            setFolder(QDir(path).isEmpty() ? path : path + QStringLiteral("/merged"));
    });
    connect(m_remove, &QPushButton::clicked, this, [this] {
        const int row = m_table->currentRow();
        if (row < 0)
            return;
        takeNames();
        m_sources.removeAt(row);
        fill();
    });
    connect(m_folder, &QLineEdit::textChanged, m_note, &QLabel::clear);
    connect(m_folder, &QLineEdit::textChanged, this, &MergeDialog::updateState);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &MergeDialog::updateState);
    updateState();
}

bool MergeDialog::addSource(const QString &path)
{
    if (std::any_of(m_sources.cbegin(), m_sources.cend(), [&path](const DatasetMerge::Source &one) { return QFileInfo(one.path) == QFileInfo(path); }))
        return false;
    DatasetMerge::Source source;
    QString error;
    bool ok = false;
    ProgressRunner::Progress goesOn;
    ProgressRunner::run(this, windowTitle(), tr("Reading..."), [&](const ProgressRunner::Progress &progress) {
        goesOn = progress;
        ok = DatasetMerge::look(path, &source, &error);
    });
    // Reading cannot be broken off, but after Cancel nothing is added.
    if (!goesOn(0, 0))
        return false;
    if (!ok) {
        m_note->setText(QStringLiteral("<span style='color:#f0b95a'>%1</span>").arg(error.toHtmlEscaped()));
        return false;
    }
    m_note->clear();
    takeNames();
    m_sources.append(source);
    DatasetMerge::suggestNames(&m_sources);
    fill();
    return true;
}

void MergeDialog::fill()
{
    m_table->setRowCount(int(m_sources.size()));
    m_classes->setRowCount(0);
    for (int row = 0; row < m_sources.size(); ++row) {
        const DatasetMerge::Source &one = m_sources.at(row);
        auto *name = new QTableWidgetItem(one.name);
        name->setToolTip(QDir::toNativeSeparators(one.path));
        m_table->setItem(row, 0, name);
        m_table->setItem(row, 1, new QTableWidgetItem(QString::number(one.images)));
        m_table->setItem(row, 2, new QTableWidgetItem(QString::number(one.objects)));
        m_table->setItem(row, 3, new QTableWidgetItem(QString::number(one.classes.size())));
        for (const QString &label : one.classes) {
            const int at = m_classes->rowCount();
            m_classes->insertRow(at);
            auto *first = new QTableWidgetItem(label);
            auto *second = new QTableWidgetItem(one.name);
            first->setFlags(Qt::ItemIsEnabled);
            second->setFlags(Qt::ItemIsEnabled);
            first->setData(Qt::UserRole, row);
            m_classes->setItem(at, 0, first);
            m_classes->setItem(at, 1, second);
            m_classes->setItem(at, 2, new QTableWidgetItem(one.rename.value(label, label)));
        }
    }
    updateState();
}

void MergeDialog::takeNames()
{
    for (int row = 0; row < m_classes->rowCount(); ++row) {
        const int source = m_classes->item(row, 0)->data(Qt::UserRole).toInt();
        if (source < m_sources.size())
            m_sources[source].rename.insert(m_classes->item(row, 0)->text(), m_classes->item(row, 2)->text().simplified());
    }
}

QVector<DatasetMerge::Source> MergeDialog::sources() const
{
    return m_sources;
}

DatasetMerge::Options MergeDialog::options() const
{
    DatasetMerge::Options options;
    options.doubles = DatasetMerge::Doubles(m_doubles->currentData().toInt());
    options.onlyLabelled = m_onlyLabelled->isChecked();
    options.link = m_link->isChecked();
    return options;
}

QString MergeDialog::folder() const
{
    return QDir::cleanPath(QDir::fromNativeSeparators(m_folder->text().trimmed()));
}

void MergeDialog::setFolder(const QString &folder)
{
    m_folder->setText(QDir::toNativeSeparators(folder));
}

void MergeDialog::updateState()
{
    m_remove->setEnabled(m_table->currentRow() >= 0);
    m_merge->setEnabled(m_sources.size() >= 2 && !m_folder->text().trimmed().isEmpty());
    m_merge->setToolTip(m_sources.size() < 2 ? tr("Add at least two") : m_folder->text().trimmed().isEmpty() ? tr("Choose a new folder") : QString());
}
