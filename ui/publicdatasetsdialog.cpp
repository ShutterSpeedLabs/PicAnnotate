#include "publicdatasetsdialog.h"

#include "recentpaths.h"

#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

PublicDatasetsDialog::PublicDatasetsDialog(QWidget *parent)
    : QDialog(parent)
    , m_fetch(new PublicDatasetFetch(this))
    , m_list(new QTreeWidget(this))
    , m_about(new QLabel(this))
    , m_choice(new QWidget(this))
    , m_find(new QLineEdit(this))
    , m_classes(new QListWidget(this))
    , m_most(new QSpinBox(this))
    , m_folder(new QLineEdit(this))
    , m_size(new QLabel(this))
    , m_what(new QLabel(this))
    , m_bar(new QProgressBar(this))
    , m_start(new QPushButton(this))
    , m_cache(QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/datasets"))
{
    setWindowTitle(tr("Get a Public Dataset"));
    setObjectName(QStringLiteral("publicDatasetsDialog"));
    m_list->setObjectName(QStringLiteral("publicList"));
    m_classes->setObjectName(QStringLiteral("publicClasses"));
    m_most->setObjectName(QStringLiteral("publicMost"));
    m_folder->setObjectName(QStringLiteral("publicFolder"));
    m_start->setObjectName(QStringLiteral("publicStart"));
    m_list->setHeaderLabels({tr("Dataset"), tr("Images")});
    m_list->setRootIsDecorated(false);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    const QVector<PublicDataset> all = PublicDataset::all();
    for (int i = 0; i < all.size(); ++i) {
        const PublicDataset &one = all.at(i);
        auto *item = new QTreeWidgetItem(m_list, {one.name, one.canBeFetched() ? QLocale().toString(one.images) : tr("website")});
        item->setData(0, Qt::UserRole, i);
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
    }
    m_about->setWordWrap(true);
    m_about->setTextFormat(Qt::RichText);
    m_about->setOpenExternalLinks(true);
    m_about->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_find->setPlaceholderText(tr("Find a class"));
    m_find->setClearButtonEnabled(true);
    m_most->setRange(1, 200000);
    m_most->setValue(500);
    m_most->setGroupSeparatorShown(true);
    m_size->setWordWrap(true);
    m_what->setWordWrap(true);
    m_bar->hide();

    auto *choose = new QPushButton(tr("Choose..."), this);
    auto *folderRow = new QHBoxLayout;
    folderRow->addWidget(m_folder, 1);
    folderRow->addWidget(choose);
    auto *form = new QFormLayout;
    form->addRow(tr("Classes (none ticked: all):"), m_find);
    form->addRow(m_classes);
    form->addRow(tr("Images, at most:"), m_most);
    form->setContentsMargins(0, 0, 0, 0);
    m_choice->setLayout(form);
    auto *right = new QWidget(this);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->addWidget(m_about);
    rightLayout->addWidget(m_choice, 1);
    rightLayout->addStretch();
    auto *splitter = new QSplitter(this);
    splitter->addWidget(m_list);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 2);
    splitter->setStretchFactor(1, 3);
    splitter->setChildrenCollapsible(false);
    auto *target = new QFormLayout;
    target->addRow(tr("New folder:"), folderRow);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    buttons->addButton(m_start, QDialogButtonBox::ActionRole);
    m_start->setAutoDefault(false);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(splitter, 1);
    layout->addLayout(target);
    layout->addWidget(m_size);
    layout->addWidget(m_what);
    layout->addWidget(m_bar);
    layout->addWidget(buttons);
    resize(820, 600);

    connect(buttons, &QDialogButtonBox::rejected, this, &PublicDatasetsDialog::reject);
    connect(m_list, &QTreeWidget::currentItemChanged, this, &PublicDatasetsDialog::showCurrent);
    connect(m_find, &QLineEdit::textChanged, this, [this](const QString &text) {
        for (int row = 0; row < m_classes->count(); ++row)
            m_classes->item(row)->setHidden(!m_classes->item(row)->text().contains(text.trimmed(), Qt::CaseInsensitive));
    });
    connect(m_classes, &QListWidget::itemChanged, this, &PublicDatasetsDialog::updateState);
    connect(m_most, &QSpinBox::valueChanged, this, &PublicDatasetsDialog::updateState);
    connect(m_folder, &QLineEdit::textEdited, this, [this] { m_folderChosen = true; updateState(); });
    connect(choose, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getExistingDirectory(this, tr("Folder for the Dataset"), RecentPaths::dir(RecentPaths::Fetched));
        if (path.isEmpty())
            return;
        m_folderChosen = true;
        m_folder->setText(QDir::toNativeSeparators(PublicDatasetFetch::folderProblem(path).isEmpty() ? path : path + QLatin1Char('/') + current().id));
        updateState();
    });
    connect(m_start, &QPushButton::clicked, this, &PublicDatasetsDialog::fetchOrStop);
    connect(m_fetch, &PublicDatasetFetch::progress, this, [this](const QString &what, qint64 done, qint64 total) {
        const bool bytes = total > 1000000;
        m_what->setText(total <= 0 ? what + QStringLiteral("...")
                        : bytes ? tr("%1: %2 of %3").arg(what, QLocale().formattedDataSize(done), QLocale().formattedDataSize(total))
                                : tr("%1: %2 of %3").arg(what, QLocale().toString(done), QLocale().toString(total)));
        m_bar->setRange(0, total <= 0 ? 0 : 1000);
        m_bar->setValue(total <= 0 ? 0 : int(1000 * done / total));
    });
    connect(m_fetch, &PublicDatasetFetch::finished, this, [this](bool ok, const QString &error, int images) {
        m_fetching = false;
        m_bar->hide();
        updateState();
        if (ok) {
            RecentPaths::remember(RecentPaths::Datasets, folder());
            RecentPaths::remember(RecentPaths::Fetched, QFileInfo(folder()).absolutePath());
            accept();
            return;
        }
        m_what->setText(error.isEmpty() ? tr("Stopped after %1 images. Started again with the same folder, it goes on from there.").arg(images)
                                        : QStringLiteral("<span style='color:#f0b95a'>%1</span>").arg(error.toHtmlEscaped()));
    });
    m_list->setCurrentItem(m_list->topLevelItem(0));
}

PublicDataset PublicDatasetsDialog::current() const
{
    const QTreeWidgetItem *item = m_list->currentItem();
    return item ? PublicDataset::all().value(item->data(0, Qt::UserRole).toInt()) : PublicDataset();
}

QString PublicDatasetsDialog::folder() const
{
    const QString text = m_folder->text().trimmed();
    return text.isEmpty() ? QString() : QDir::cleanPath(QDir::fromNativeSeparators(text));
}

void PublicDatasetsDialog::showCurrent()
{
    const PublicDataset one = current();
    m_about->setText(QStringLiteral("<h3>%1</h3><p>%2</p><p>%3</p><p><a href=\"%4\">%4</a></p>").arg(one.name.toHtmlEscaped(), one.about.toHtmlEscaped(), one.licence.toHtmlEscaped(), one.website.toHtmlEscaped()));
    m_choice->setVisible(!one.classes.isEmpty());
    {
        const QSignalBlocker quiet(m_classes);
        m_classes->clear();
        for (const QString &name : one.classes) {
            auto *item = new QListWidgetItem(name, m_classes);
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
            item->setCheckState(Qt::Unchecked);
        }
    }
    m_find->clear();
    m_most->setMaximum(std::max(1, one.images));
    if (!m_folderChosen) {
        // Not where a dataset was opened last: this one would come to lie inside of that.
        const QString start = RecentPaths::dir(RecentPaths::Fetched, RecentPaths::ownFolder(QStringLiteral("PicAnnotate datasets")));
        m_folder->setText(!one.canBeFetched() ? QString() : QDir::toNativeSeparators(start + QLatin1Char('/') + one.id));
    }
    m_what->clear();
    updateState();
}

void PublicDatasetsDialog::updateState()
{
    const PublicDataset one = current();
    m_list->setEnabled(!m_fetching);
    m_choice->setEnabled(!m_fetching);
    m_folder->setEnabled(!m_fetching && one.canBeFetched());
    if (!one.canBeFetched()) {
        m_start->setText(tr("Open the Website"));
        m_start->setEnabled(true);
        m_size->setText(tr("Its owners give it out themselves. Afterwards, open its folder with File > Open Folder."));
        return;
    }
    m_start->setText(m_fetching ? tr("Stop") : tr("Fetch and Open"));
    const bool cached = PublicDatasetFetch::labelsAreHere(one, m_cache);
    const QString size = QLocale().formattedDataSize(one.bytesFor(m_most->value(), cached), 1);
    m_size->setText(one.classes.isEmpty() ? tr("%1 are fetched and unpacked.").arg(size) : cached ? tr("About %1 are fetched.").arg(size)
                                                                     : tr("About %1 are fetched; %2 of it are tables of labels, which are kept for the next time.").arg(size, QLocale().formattedDataSize(one.labelBytes, 1)));
    const QString problem = PublicDatasetFetch::folderProblem(folder());
    m_start->setEnabled(m_fetching || problem.isEmpty());
    m_start->setToolTip(m_fetching ? QString() : problem);
}

void PublicDatasetsDialog::fetchOrStop()
{
    const PublicDataset one = current();
    if (!one.canBeFetched()) {
        QDesktopServices::openUrl(QUrl(one.website));
        return;
    }
    if (m_fetching) {
        m_fetch->cancel();
        return;
    }
    PublicDatasetFetch::Request request;
    request.dataset = one;
    for (int row = 0; row < m_classes->count(); ++row) {
        if (m_classes->item(row)->checkState() == Qt::Checked)
            request.classes << m_classes->item(row)->text();
    }
    request.most = m_most->value();
    request.folder = folder();
    request.cache = m_cache;
    m_fetching = true;
    m_bar->setRange(0, 0);
    m_bar->show();
    updateState();
    m_fetch->start(request);
}

void PublicDatasetsDialog::reject()
{
    if (m_fetching)
        m_fetch->cancel();
    QDialog::reject();
}
