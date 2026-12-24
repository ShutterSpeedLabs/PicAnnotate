#include "modelmanagerdialog.h"
#include "runonwidget.h"

#include "../ai/bundledmodels.h"
#include "../ai/modeldownload.h"
#include "../ai/modelmanager.h"
#include "../ai/onnxsession.h"
#include "../ai/serverdetector.h"
#include "recentpaths.h"
#include "../remote/remotemodel.h"
#include "../remote/workplace.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace {

const int kModelIdRole = Qt::UserRole + 1;

// Tasks in the order the dialog groups them, which is roughly the order a user
// meets them: detect something, refine it, then name it.
const ModelTask kGroupedTasks[] = {
    ModelTask::Detection,
    ModelTask::Segmentation,
    ModelTask::TextDetection,
    ModelTask::ExampleDetection,
    ModelTask::SamEncoder,
    ModelTask::SamDecoder,
    ModelTask::SamVideo,
    ModelTask::ClipImage,
    ModelTask::ClipText,
    ModelTask::Classification,
    ModelTask::MaskEncoder,
    ModelTask::TextFinder,
    ModelTask::TextReader,
};

QString formatBytes(qint64 bytes)
{
    if (bytes <= 0)
        return QString();
    if (bytes < 1024LL * 1024LL)
        return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 0);
    return QStringLiteral("%1 MB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 1);
}

// Small form for registering a model the catalogue does not ship. No Q_OBJECT:
// it has no signals of its own and everything is wired with lambdas.
class AddModelDialog : public QDialog
{
public:
    explicit AddModelDialog(QWidget *parent)
        : QDialog(parent)
        , m_id(new QLineEdit(this))
        , m_name(new QLineEdit(this))
        , m_task(new QComboBox(this))
        , m_runtime(new QComboBox(this))
        , m_file(new QLineEdit(this))
        , m_url(new QLineEdit(this))
        , m_sha(new QLineEdit(this))
    {
        setWindowTitle(QStringLiteral("Add Model"));

        for (ModelTask task : kGroupedTasks)
            m_task->addItem(modelTaskDisplayName(task), static_cast<int>(task));

        m_runtime->addItem(modelRuntimeDisplayName(ModelRuntime::OnnxRuntime),
                           static_cast<int>(ModelRuntime::OnnxRuntime));
        m_runtime->addItem(modelRuntimeDisplayName(ModelRuntime::OpenCvDnn),
                           static_cast<int>(ModelRuntime::OpenCvDnn));

        m_id->setPlaceholderText(QStringLiteral("my-yolov8-custom"));
        m_name->setPlaceholderText(QStringLiteral("My fine-tuned detector"));
        m_url->setPlaceholderText(QStringLiteral("optional https:// download URL"));
        m_sha->setPlaceholderText(QStringLiteral("optional SHA-256, verified after download"));

        auto *browse = new QPushButton(QStringLiteral("Browse..."), this);
        auto *fileRow = new QHBoxLayout;
        fileRow->addWidget(m_file);
        fileRow->addWidget(browse);

        auto *form = new QFormLayout;
        form->addRow(QStringLiteral("Id:"), m_id);
        form->addRow(QStringLiteral("Name:"), m_name);
        form->addRow(QStringLiteral("Task:"), m_task);
        form->addRow(QStringLiteral("Runtime:"), m_runtime);
        form->addRow(QStringLiteral("ONNX file:"), fileRow);
        form->addRow(QStringLiteral("Download URL:"), m_url);
        form->addRow(QStringLiteral("SHA-256:"), m_sha);

        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);

        auto *layout = new QVBoxLayout(this);
        auto *note = new QLabel(
            QStringLiteral("Pick the file you already have, or give a URL to download it from. "
                           "An id that matches a built-in model replaces that entry."),
            this);
        note->setWordWrap(true);
        note->setStyleSheet(QStringLiteral("color: gray;"));
        layout->addWidget(note);
        layout->addLayout(form);
        layout->addWidget(buttons);

        connect(browse, &QPushButton::clicked, this, [this] {
            const QString start = m_file->text().isEmpty()
                                      ? RecentPaths::dir(RecentPaths::Models,
                                                         ModelManager::downloadDirectory())
                                      : m_file->text();
            const QString path = QFileDialog::getOpenFileName(
                this, QStringLiteral("Select model file"), start,
                QStringLiteral("Model files (*.onnx *.pgvq);;All files (*)"));
            if (!path.isEmpty()) {
                RecentPaths::remember(RecentPaths::Models, path);
                m_file->setText(path);
                if (m_id->text().isEmpty())
                    m_id->setText(QFileInfo(path).completeBaseName());
            }
        });
        connect(buttons, &QDialogButtonBox::accepted, this, [this] {
            if (m_id->text().trimmed().isEmpty()) {
                QMessageBox::warning(this, QStringLiteral("Add Model"),
                                     QStringLiteral("An id is required."));
                return;
            }
            if (m_file->text().trimmed().isEmpty() && m_url->text().trimmed().isEmpty()) {
                QMessageBox::warning(
                    this, QStringLiteral("Add Model"),
                    QStringLiteral("Give either a file on disk or a download URL."));
                return;
            }
            accept();
        });
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    }

    ModelSpec spec() const
    {
        ModelSpec result;
        result.id = m_id->text().trimmed();
        result.displayName = m_name->text().trimmed().isEmpty() ? result.id
                                                                : m_name->text().trimmed();
        result.description = QStringLiteral("Added by you.");
        result.task = static_cast<ModelTask>(m_task->currentData().toInt());
        result.runtime = static_cast<ModelRuntime>(m_runtime->currentData().toInt());
        result.downloadUrl = m_url->text().trimmed();
        result.sha256 = m_sha->text().trimmed().toLower();

        const QString chosen = m_file->text().trimmed();
        result.fileName = chosen.isEmpty() ? result.id + QStringLiteral(".onnx")
                                           : QFileInfo(chosen).fileName();
        return result;
    }

    // Absolute path the user picked, empty when they only gave a URL.
    QString chosenFilePath() const { return m_file->text().trimmed(); }

private:
    QLineEdit *m_id;
    QLineEdit *m_name;
    QComboBox *m_task;
    QComboBox *m_runtime;
    QLineEdit *m_file;
    QLineEdit *m_url;
    QLineEdit *m_sha;
};

} // namespace

ModelManagerDialog::ModelManagerDialog(QWidget *parent)
    : QDialog(parent)
    , m_runtimeBanner(new QLabel(this))
    , m_runOn(new RunOnWidget(this))
    , m_tree(new QTreeWidget(this))
    , m_detailTitle(new QLabel(this))
    , m_detailBody(new QLabel(this))
    , m_detailPath(new QLabel(this))
    , m_detailHint(new QLabel(this))
    , m_progress(new QProgressBar(this))
    , m_useButton(new QPushButton(QStringLiteral("Use for this task"), this))
    , m_locateButton(new QPushButton(QStringLiteral("Locate file..."), this))
    , m_downloadButton(new QPushButton(QStringLiteral("Download"), this))
    , m_clearButton(new QPushButton(QStringLiteral("Clear override"), this))
    , m_addButton(new QPushButton(QStringLiteral("Add model..."), this))
    , m_removeButton(new QPushButton(QStringLiteral("Remove"), this))
    , m_buttons(new QDialogButtonBox(QDialogButtonBox::Close, this))
{
    setWindowTitle(QStringLiteral("Model Manager"));
    resize(940, 600);

    m_runtimeBanner->setWordWrap(true);

    m_tree->setColumnCount(4);
    m_tree->setHeaderLabels({QStringLiteral("Model"), QStringLiteral("Runtime"),
                             QStringLiteral("Status"), QStringLiteral("In use")});
    m_tree->setRootIsDecorated(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);

    m_detailTitle->setStyleSheet(QStringLiteral("font-weight: bold;"));
    for (QLabel *label : {m_detailBody, m_detailPath, m_detailHint}) {
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    }
    m_detailPath->setStyleSheet(QStringLiteral("color: gray;"));
    m_detailHint->setStyleSheet(QStringLiteral("font-family: monospace;"));
    m_detailHint->setOpenExternalLinks(true);

    m_progress->setVisible(false);
    m_progress->setRange(0, 100);

    auto *actionColumn = new QVBoxLayout;
    actionColumn->addWidget(m_useButton);
    actionColumn->addWidget(m_downloadButton);
    actionColumn->addWidget(m_locateButton);
    actionColumn->addWidget(m_clearButton);
    actionColumn->addSpacing(12);
    actionColumn->addWidget(m_addButton);
    auto *trained = new QPushButton(tr("Add a trained model..."), this);
    trained->setObjectName(QStringLiteral("addTrainedModel"));
    trained->setToolTip(tr("One that AI > Train a Detector made, here or on another computer: choose its model.json"));
    connect(trained, &QPushButton::clicked, this, &ModelManagerDialog::onAddTrainedClicked);
    actionColumn->addWidget(trained);
    auto *server = new QPushButton(tr("Add a model server..."), this);
    server->setObjectName(QStringLiteral("addModelServer"));
    server->setToolTip(tr("A model of your own that runs as a server on this computer or network"));
    connect(server, &QPushButton::clicked, this, &ModelManagerDialog::onAddServerClicked);
    actionColumn->addWidget(server);
    actionColumn->addWidget(m_removeButton);
    actionColumn->addStretch();

    auto *details = new QGroupBox(QStringLiteral("Details"), this);
    auto *detailLayout = new QVBoxLayout(details);
    detailLayout->addWidget(m_detailTitle);
    detailLayout->addWidget(m_detailBody);
    detailLayout->addWidget(m_detailPath);
    detailLayout->addWidget(m_detailHint);
    detailLayout->addWidget(m_progress);
    detailLayout->addStretch();

    auto *middle = new QHBoxLayout;
    middle->addWidget(m_tree, 3);
    middle->addLayout(actionColumn);

    auto *providerRow = new QHBoxLayout;
    providerRow->addWidget(new QLabel(QStringLiteral("Run models on:"), this), 0, Qt::AlignTop);
    providerRow->addWidget(m_runOn, 1);

    auto *openFolder = new QPushButton(QStringLiteral("Open models folder"), this);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_runtimeBanner);
    layout->addLayout(providerRow);
    layout->addLayout(middle, 3);
    layout->addWidget(details, 2);

    m_buttons->addButton(openFolder, QDialogButtonBox::ActionRole);
    layout->addWidget(m_buttons);

    connect(m_tree, &QTreeWidget::itemSelectionChanged, this,
            &ModelManagerDialog::onSelectionChanged);
    connect(m_useButton, &QPushButton::clicked, this, &ModelManagerDialog::onUseClicked);
    connect(m_locateButton, &QPushButton::clicked, this, &ModelManagerDialog::onLocateClicked);
    connect(m_downloadButton, &QPushButton::clicked, this, &ModelManagerDialog::onDownloadClicked);
    connect(m_clearButton, &QPushButton::clicked, this,
            &ModelManagerDialog::onClearOverrideClicked);
    connect(m_addButton, &QPushButton::clicked, this, &ModelManagerDialog::onAddCustomClicked);
    connect(m_removeButton, &QPushButton::clicked, this,
            &ModelManagerDialog::onRemoveCustomClicked);
    connect(openFolder, &QPushButton::clicked, this, &ModelManagerDialog::onOpenFolderClicked);
    connect(m_runOn, &RunOnWidget::chosen, this, [this](const QString &choice) {
        ModelManager::instance().setProviderChoice(choice);
    });
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(&ModelManager::instance(), &ModelManager::availabilityChanged, this,
            &ModelManagerDialog::onAvailabilityChanged);

    refreshRuntimeBanner();
    buildTree();
    refreshDetails();
}

void ModelManagerDialog::refreshRuntimeBanner()
{
    if (WorkPlace::isAway()) {
        m_runtimeBanner->setText(QStringLiteral("Models run on %1. One that is only here is sent there when it is used for the first time.").arg(WorkPlace::instance().name()));
        m_runtimeBanner->setStyleSheet(QStringLiteral("color: gray;"));
    } else if (ModelManager::onnxRuntimeAvailable()) {
        m_runtimeBanner->setText(
            QStringLiteral("ONNX Runtime %1 is available and runs the models.")
                .arg(ModelManager::onnxRuntimeVersion()));
        m_runtimeBanner->setStyleSheet(QStringLiteral("color: gray;"));
    } else {
        m_runtimeBanner->setText(
            QStringLiteral("This build has no ONNX Runtime, so SAM and CLIP cannot run. "
                           "YOLO still works through OpenCV DNN. See docs/AI_SETUP.md to "
                           "rebuild with ONNX Runtime."));
        m_runtimeBanner->setStyleSheet(QStringLiteral("color: #c07000; font-weight: bold;"));
    }
}

void ModelManagerDialog::buildTree()
{
    const QString previous = currentModelId();

    m_tree->clear();
    const ModelManager &manager = ModelManager::instance();

    for (ModelTask task : kGroupedTasks) {
        const QVector<ModelSpec> specs = manager.registry().modelsForTask(task);
        if (specs.isEmpty())
            continue;

        auto *group = new QTreeWidgetItem(m_tree);
        group->setText(0, modelTaskDisplayName(task));
        group->setFirstColumnSpanned(true);
        group->setFlags(group->flags() & ~Qt::ItemIsSelectable);
        QFont bold = group->font(0);
        bold.setBold(true);
        group->setFont(0, bold);

        for (const ModelSpec &spec : specs) {
            auto *item = new QTreeWidgetItem(group);
            item->setData(0, kModelIdRole, spec.id);
            refreshItem(item);
            if (spec.id == previous)
                m_tree->setCurrentItem(item);
        }

        group->setExpanded(true);
    }
}

void ModelManagerDialog::refreshItem(QTreeWidgetItem *item)
{
    if (!item)
        return;

    const QString id = item->data(0, kModelIdRole).toString();
    const ModelManager &manager = ModelManager::instance();
    const ModelSpec *spec = manager.registry().model(id);
    if (!spec)
        return;

    item->setText(0, spec->displayName);
    item->setText(1, modelRuntimeDisplayName(spec->runtime));

    QString reason;
    const bool usable = manager.isUsable(id, &reason);
    const bool onDisk = manager.isAvailable(id);

    if (usable) {
        item->setText(2, QStringLiteral("Ready"));
        item->setForeground(2, QBrush());
    } else if (onDisk) {
        // The file is there but the runtime is not: worth distinguishing, since
        // downloading again would not help.
        item->setText(2, QStringLiteral("Runtime missing"));
        item->setForeground(2, QBrush(QColor(0xc0, 0x70, 0x00)));
    } else {
        item->setText(2, spec->isDownloadable() ? QStringLiteral("Not downloaded")
                                                : QStringLiteral("Not installed"));
        item->setForeground(2, QBrush(QColor(0x90, 0x90, 0x90)));
    }

    const bool selected = manager.selectedModelId(spec->task) == spec->id;
    item->setText(3, selected ? QStringLiteral("✓") : QString());
    item->setToolTip(3, selected
                            ? QStringLiteral("Used for %1").arg(modelTaskDisplayName(spec->task))
                            : QString());
    item->setToolTip(2, reason);
}

QString ModelManagerDialog::currentModelId() const
{
    const QTreeWidgetItem *item = m_tree->currentItem();
    if (!item)
        return QString();
    return item->data(0, kModelIdRole).toString();
}

const ModelSpec *ModelManagerDialog::currentSpec() const
{
    const QString id = currentModelId();
    return id.isEmpty() ? nullptr : ModelManager::instance().registry().model(id);
}

void ModelManagerDialog::onSelectionChanged()
{
    refreshDetails();
}

void ModelManagerDialog::refreshDetails()
{
    const ModelSpec *spec = currentSpec();
    ModelManager &manager = ModelManager::instance();

    if (!spec) {
        m_detailTitle->setText(QStringLiteral("No model selected"));
        m_detailBody->clear();
        m_detailPath->clear();
        m_detailHint->clear();
        m_useButton->setEnabled(false);
        m_locateButton->setEnabled(false);
        m_downloadButton->setEnabled(false);
        m_clearButton->setEnabled(false);
        m_removeButton->setEnabled(false);
        return;
    }

    const QString id = spec->id;
    const QString path = manager.localPath(id);
    const bool pinned = !manager.userPath(id).isEmpty();

    m_detailTitle->setText(spec->displayName);

    QString body = spec->description;
    if (!spec->license.isEmpty()) {
        body += QStringLiteral("\n\nLicence: %1").arg(spec->license);
        if (!spec->licenseUrl.isEmpty())
            body += QStringLiteral(" — %1").arg(spec->licenseUrl);
    }
    if (!spec->companionId.isEmpty()) {
        const ModelSpec *companion = manager.registry().model(spec->companionId);
        body += QStringLiteral("\n\nMust be paired with: %1")
                    .arg(companion ? companion->displayName : spec->companionId);
    }
    m_detailBody->setText(body);

    if (path.isEmpty()) {
        m_detailPath->setText(
            QStringLiteral("Not found. Looked for \"%1\" in:\n  %2")
                .arg(spec->fileName, manager.searchPaths().join(QStringLiteral("\n  "))));
    } else if (RemoteModels::isPlaceholder(path)) {
        m_detailPath->setText(QStringLiteral("On %1, which does the work now. Not on this computer.").arg(WorkPlace::instance().name()));
    } else {
        m_detailPath->setText(pinned ? QStringLiteral("Pinned to: %1").arg(path)
                              : BundledModels::isEmbedded(path)
                                  ? QStringLiteral("Built into PicAnnotate. A file named \"%1\" in "
                                                   "the models folder or the download folder "
                                                   "replaces it.").arg(spec->fileName)
                                  : QStringLiteral("Found at: %1").arg(path));
    }

    if (path.isEmpty() && !spec->sourceHint.isEmpty())
        m_detailHint->setText(spec->sourceHint);
    else
        m_detailHint->clear();

    const bool downloading = manager.isDownloading(id);
    m_useButton->setEnabled(manager.isUsable(id)
                            && manager.selectedModelId(spec->task) != id);
    m_locateButton->setEnabled(!downloading);
    m_downloadButton->setEnabled(spec->isDownloadable() && !downloading);
    m_downloadButton->setText(downloading ? QStringLiteral("Downloading...")
                                          : WorkPlace::isAway() ? QStringLiteral("Download to %1").arg(WorkPlace::instance().name())
                                                                : QStringLiteral("Download"));
    m_clearButton->setEnabled(pinned && !downloading);
    m_removeButton->setEnabled(manager.registry().isUserModel(id) && !downloading);

    if (!downloading && m_downloadingId != id)
        m_progress->setVisible(false);
}

void ModelManagerDialog::onUseClicked()
{
    const ModelSpec *spec = currentSpec();
    if (!spec)
        return;

    ModelManager::instance().use(spec->id);

    // The tick moves between siblings, and with a model's other half in another group.
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        QTreeWidgetItem *group = m_tree->topLevelItem(g);
        for (int i = 0; i < group->childCount(); ++i)
            refreshItem(group->child(i));
    }
    refreshDetails();
}

void ModelManagerDialog::onLocateClicked()
{
    const ModelSpec *spec = currentSpec();
    if (!spec)
        return;

    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Locate %1").arg(spec->displayName),
        RecentPaths::dir(RecentPaths::Models, ModelManager::downloadDirectory()),
        QStringLiteral("Model files (*.onnx *.pgvq);;All files (*)"));
    if (path.isEmpty())
        return;
    RecentPaths::remember(RecentPaths::Models, path);

    ModelManager::instance().setUserPath(spec->id, path);
}

void ModelManagerDialog::onClearOverrideClicked()
{
    if (const ModelSpec *spec = currentSpec())
        ModelManager::instance().clearUserPath(spec->id);
}

void ModelManagerDialog::onDownloadClicked()
{
    const ModelSpec *spec = currentSpec();
    if (!spec)
        return;

    // Downloading executes nothing, but it does put a multi-hundred-megabyte
    // file on disk from a third party, so the source and the licence are stated
    // before anything is fetched.
    QStringList parts = ModelManager::instance().toDownload(spec->id);
    if (!parts.contains(spec->id))
        parts.prepend(spec->id);   // it is here, and wanted afresh
    QString message = WorkPlace::isAway() ? QStringLiteral("%3 downloads %1 from:\n\n%2\n").arg(spec->displayName, spec->downloadUrl, WorkPlace::instance().name())
                                          : QStringLiteral("Download %1 from:\n\n%2\n").arg(spec->displayName, spec->downloadUrl);
    qint64 bytes = 0;
    for (const QString &id : std::as_const(parts)) {
        const ModelSpec *part = ModelManager::instance().registry().model(id);
        bytes += part->totalBytes();
        if (id != spec->id)
            message += QStringLiteral("\nIt works with %1 only, which is fetched too.").arg(part->displayName);
    }
    if (bytes > 0)
        message += QStringLiteral("\nSize: about %1").arg(formatBytes(bytes));
    if (!spec->license.isEmpty())
        message += QStringLiteral("\nLicence: %1").arg(spec->license);
    if (spec->license.startsWith(QLatin1String("SAM License")))
        message += tr("\n%1\nWhoever downloads or uses the model agrees to it. It does not allow use for military, weapons, "
                      "nuclear or espionage purposes.").arg(spec->licenseUrl);
    message += spec->sha256.isEmpty()
                   ? QStringLiteral("\n\nNo checksum is recorded for this entry, so the "
                                    "download cannot be verified.")
                   : QStringLiteral("\n\nThe download will be verified against its "
                                    "recorded SHA-256.");
    message += QStringLiteral("\n\nIt will be saved to:\n%1")
                   .arg(ModelManager::downloadDirectory());

    if (QMessageBox::question(this, QStringLiteral("Download Model"), message,
                              QMessageBox::Ok | QMessageBox::Cancel)
        != QMessageBox::Ok) {
        return;
    }

    m_wantedId = spec->id;
    m_toDownload = parts;
    startNextDownload();
}

void ModelManagerDialog::startNextDownload()
{
    ModelManager &manager = ModelManager::instance();
    if (m_toDownload.isEmpty()) {
        // Whoever has no model for this task yet fetched this one to use it.
        const ModelSpec *wanted = manager.registry().model(m_wantedId);
        if (wanted && !manager.isUsable(manager.selectedModelId(wanted->task)))
            manager.use(m_wantedId);
        for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
            for (int i = 0; i < m_tree->topLevelItem(g)->childCount(); ++i)
                refreshItem(m_tree->topLevelItem(g)->child(i));
        }
        refreshDetails();
        return;
    }
    const QString modelId = m_toDownload.takeFirst();
    QString error;
    ModelDownload *download = manager.startDownload(modelId, &error);
    if (!download) {
        m_toDownload.clear();
        QMessageBox::warning(this, QStringLiteral("Download Model"), error);
        return;
    }

    m_downloadingId = modelId;
    m_progress->setVisible(true);
    m_progress->setRange(0, 0);   // indeterminate until the first size is known
    m_progress->setFormat(QStringLiteral("%1 — starting...").arg(manager.registry().model(modelId)->displayName));

    connect(download, &ModelDownload::progress, this,
            [this, modelId](qint64 received, qint64 total) {
                if (m_downloadingId != modelId)
                    return;
                if (total > 0) {
                    m_progress->setRange(0, 100);
                    m_progress->setValue(static_cast<int>(received * 100 / total));
                    m_progress->setFormat(QStringLiteral("%1 of %2 (%p%)")
                                              .arg(formatBytes(received), formatBytes(total)));
                } else {
                    m_progress->setFormat(QStringLiteral("%1 downloaded")
                                              .arg(formatBytes(received)));
                }
            });
    connect(download, &ModelDownload::finished, this,
            [this, modelId](bool ok, const QString &failure) {
                if (m_downloadingId == modelId) {
                    m_downloadingId.clear();
                    m_progress->setVisible(false);
                }
                if (!ok) {
                    m_toDownload.clear();
                    QMessageBox::warning(this, QStringLiteral("Download Model"), failure);
                    refreshDetails();
                    return;
                }
                onAvailabilityChanged(modelId);
                startNextDownload();
            });

    refreshDetails();
}

void ModelManagerDialog::showTask(ModelTask task)
{
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        QTreeWidgetItem *group = m_tree->topLevelItem(g);
        for (int i = 0; i < group->childCount(); ++i) {
            const ModelSpec *spec = ModelManager::instance().registry().model(group->child(i)->data(0, kModelIdRole).toString());
            if (spec && spec->task == task) {
                m_tree->setCurrentItem(group->child(i));
                m_tree->scrollToItem(group->child(group->childCount() - 1));
                m_tree->scrollToItem(group);
                return;
            }
        }
    }
}

void ModelManagerDialog::onAvailabilityChanged(const QString &modelId)
{
    // Walk the tree rather than rebuilding it, so the selection and the scroll
    // position survive a download finishing.
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        QTreeWidgetItem *group = m_tree->topLevelItem(g);
        for (int i = 0; i < group->childCount(); ++i) {
            QTreeWidgetItem *item = group->child(i);
            // No name: another computer does the work, and has other models.
            if (modelId.isEmpty() || item->data(0, kModelIdRole).toString() == modelId)
                refreshItem(item);
        }
    }
    refreshDetails();
}

void ModelManagerDialog::onOpenFolderClicked()
{
    const QString dir = ModelManager::downloadDirectory();
    QDir().mkpath(dir);
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void ModelManagerDialog::onAddCustomClicked()
{
    AddModelDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const ModelSpec spec = dialog.spec();
    QString error;
    if (!ModelManager::instance().registry().addUserModel(spec, &error)) {
        QMessageBox::warning(this, QStringLiteral("Add Model"), error);
        return;
    }

    // A file chosen by hand lives wherever the user keeps it, so pin it rather
    // than expecting a copy in the models folder.
    const QString chosen = dialog.chosenFilePath();
    if (!chosen.isEmpty())
        ModelManager::instance().setUserPath(spec.id, chosen);

    buildTree();
    refreshDetails();
}

void ModelManagerDialog::onAddTrainedClicked()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Add a Trained Model"), RecentPaths::dir(RecentPaths::Exports),
                                                      tr("Trained model (model.json)"));
    if (path.isEmpty())
        return;
    QString error;
    const QString id = ModelManager::instance().addTrained(path, QString(), &error);
    if (id.isEmpty()) {
        QMessageBox::warning(this, tr("Add a Trained Model"), error);
        return;
    }
    RecentPaths::remember(RecentPaths::Exports, QFileInfo(path).absolutePath());
    buildTree();
    refreshDetails();
}

void ModelManagerDialog::onAddServerClicked()
{
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Add a Model Server"));
    dialog.setObjectName(QStringLiteral("modelServerDialog"));
    auto *intro = new QLabel(tr("Servers made with Label Studio's \"ML backend\" work, and a model of your own with a page of Python: "
                                "<a href=\"save\">save the example</a>. The server gets the images, so it has to be on this computer or your own network."), &dialog);
    intro->setWordWrap(true);
    auto *url = new QLineEdit(QStringLiteral("http://localhost:9090"), &dialog);
    url->setObjectName(QStringLiteral("modelServerUrl"));
    auto *name = new QLineEdit(&dialog);
    auto *classes = new QPlainTextEdit(m_projectClasses.join(QLatin1Char('\n')), &dialog);
    classes->setObjectName(QStringLiteral("modelServerClasses"));
    classes->setToolTip(tr("One on each line, as the model calls them"));
    classes->setMaximumHeight(120);
    auto *outlines = new QCheckBox(tr("It gives outlines"), &dialog);
    auto *result = new QLabel(&dialog);
    result->setWordWrap(true);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Add"));
    auto *form = new QFormLayout;
    form->addRow(tr("Address:"), url);
    form->addRow(tr("Name:"), name);
    form->addRow(tr("Classes:"), classes);
    form->addRow(QString(), outlines);
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(intro);
    layout->addLayout(form);
    layout->addWidget(result);
    layout->addWidget(buttons);
    dialog.resize(480, dialog.sizeHint().height());
    connect(intro, &QLabel::linkActivated, &dialog, [&dialog, result] {
        const QString path = QFileDialog::getSaveFileName(&dialog, tr("Save the Example"), RecentPaths::dir(RecentPaths::Exports) + QStringLiteral("/model_server.py"), tr("Python (*.py)"));
        if (path.isEmpty())
            return;
        QFile example(QStringLiteral(":/modelserver/model_server.py"));
        QFile out(path);
        const bool ok = example.open(QIODevice::ReadOnly) && out.open(QIODevice::WriteOnly) && out.write(example.readAll()) > 0;
        result->setText(ok ? tr("Saved. Put your model in place of find(), then start it with: python %1").arg(QFileInfo(path).fileName()) : out.errorString());
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        QStringList names;
        for (const QString &line : classes->toPlainText().split(QLatin1Char('\n'))) {
            if (!line.simplified().isEmpty())
                names << line.simplified();
        }
        QString model, error;
        const QString address = url->text().trimmed();
        if (!ServerDetector::look(address, &model, &error)
            || ModelManager::instance().addServer(address, name->text().trimmed().isEmpty() ? model : name->text().trimmed(), names, outlines->isChecked(), &error).isEmpty()) {
            result->setText(QStringLiteral("<span style='color:#f0b95a'>%1</span>").arg(error.toHtmlEscaped()));
            return;
        }
        dialog.accept();
    });
    if (dialog.exec() != QDialog::Accepted)
        return;
    buildTree();
    refreshDetails();
}

void ModelManagerDialog::onRemoveCustomClicked()
{
    const ModelSpec *spec = currentSpec();
    if (!spec)
        return;

    const QString id = spec->id;
    const QString name = spec->displayName;
    if (QMessageBox::question(this, QStringLiteral("Remove Model"),
                              QStringLiteral("Remove \"%1\" from the catalogue?\n\n"
                                             "The model file itself is not deleted.")
                                  .arg(name))
        != QMessageBox::Yes) {
        return;
    }

    QString error;
    if (!ModelManager::instance().registry().removeUserModel(id, &error)) {
        QMessageBox::warning(this, QStringLiteral("Remove Model"), error);
        return;
    }
    ModelManager::instance().clearUserPath(id);

    buildTree();
    refreshDetails();
}
