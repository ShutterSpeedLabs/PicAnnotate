#include "modelmanager.h"
#include "bundledmodels.h"
#include "cudasetup.h"
#include "gputrials.h"
#include "modeldownload.h"
#include "onnxsession.h"
#include "serverdetector.h"

#include "../remote/remotemodel.h"
#include "../remote/workplace.h"

#include <QFile>
#include <QJsonObject>
#include <QJsonDocument>
#include <QJsonArray>
#include <QCoreApplication>
#include <QDir>
#include <QDateTime>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>

#ifdef HAVE_ONNXRUNTIME
#include <onnxruntime_cxx_api.h>
#endif

namespace {

const char *kProviderKey = "ai/executionProvider";

} // namespace

ModelManager &ModelManager::instance()
{
    static ModelManager manager;
    return manager;
}

ModelManager::ModelManager()
    : m_network(new QNetworkAccessManager(this))
{
    m_provider = preferredProvider();
    connect(&GpuTrials::instance(), &GpuTrials::finished, this, &ModelManager::providerMayHaveChanged);
    // Fetched CUDA is tried at once, wherever the window that asked for it has gone.
    connect(&CudaSetup::instance(), &CudaSetup::finished, this, [](bool ok) {
        if (ok)
            GpuTrials::instance().start(ExecutionProvider::Cuda);
    });
    // The parts do not work with the CUDA that is installed there: the whole set is offered next.
    connect(&GpuTrials::instance(), &GpuTrials::finished, this, [](ExecutionProvider provider) {
        if (provider == ExecutionProvider::Cuda && GpuTrials::result(provider).state == GpuTrial::State::Failed)
            CudaSetup::distrustInstalled();
    });
    // Models are loaded anew in the other place, and others are there.
    WorkPlace &place = WorkPlace::instance();
    connect(&place, &WorkPlace::changed, this, [this] {
        m_provider = preferredProvider();
        emit preferredProviderChanged(m_provider);
        emit availabilityChanged(QString());
    });
    connect(&place, &WorkPlace::stateChanged, this, &ModelManager::providerMayHaveChanged);
    connect(&place, &WorkPlace::modelsChanged, this, [this] { emit availabilityChanged(QString()); });
}

QStringList ModelManager::searchPaths() const
{
    // Next to the executable first: that is where the .pro copies the models/
    // folder (the NanoTrack pair), so a shipped build works with no per-user
    // state at all. Then the download folder. Last, the models compiled into the
    // executable (tools/bundle_models.py), so a file on disk with the same name
    // always overrides the built-in copy.
    QStringList paths{programDirectory(), downloadDirectory()};
    // Folders that several people or programs share, separated as in PATH.
    paths += qEnvironmentVariable("PICANNOTATE_MODELS").split(QDir::listSeparator(), Qt::SkipEmptyParts);
    return paths << BundledModels::directory();
}

QString ModelManager::programDirectory()
{
#ifdef Q_OS_MACOS
    return QCoreApplication::applicationDirPath() + QStringLiteral("/../Resources/models");   // in the bundle
#else
    return QCoreApplication::applicationDirPath() + QStringLiteral("/models");
#endif
}

QString ModelManager::downloadDirectory()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
           + QStringLiteral("/models");
}

QString ModelManager::settingsKeyForPath(const QString &modelId) const
{
    return QStringLiteral("ai/modelPaths/") + modelId;
}

QString ModelManager::settingsKeyForSelection(ModelTask task) const
{
    return QStringLiteral("ai/selected/") + modelTaskToString(task);
}

QString ModelManager::userPath(const QString &modelId) const
{
    QSettings settings;
    return settings.value(settingsKeyForPath(modelId)).toString();
}

void ModelManager::setUserPath(const QString &modelId, const QString &absolutePath)
{
    QSettings settings;
    if (absolutePath.isEmpty())
        settings.remove(settingsKeyForPath(modelId));
    else
        settings.setValue(settingsKeyForPath(modelId), absolutePath);

    emit availabilityChanged(modelId);
}

void ModelManager::clearUserPath(const QString &modelId)
{
    setUserPath(modelId, QString());
}

QString ModelManager::localPath(const QString &modelId) const
{
    const QString here = pathHere(modelId);
    if (!WorkPlace::isAway())
        return here;
    const ModelSpec *spec = m_registry.model(modelId);
    if (!spec)
        return QString();
    // The other computer is sent it when it lacks it.
    if (!here.isEmpty()) {
        RemoteModels::remember(*spec, m_registry.labelSet(spec->labelSetId), here, here == userPath(modelId));
        return here;
    }
    return WorkPlace::modelsThere().contains(modelId) ? RemoteModels::placeholder(modelId) : QString();
}

QString ModelManager::pathHere(const QString &modelId) const
{
    const ModelSpec *spec = m_registry.model(modelId);
    if (!spec)
        return QString();

    const QString pinned = userPath(modelId);
    if (!pinned.isEmpty() && QFileInfo::exists(pinned))
        return pinned;

    for (const QString &dir : searchPaths()) {
        const QString candidate = QDir(dir).filePath(spec->fileName);
        if (QFileInfo::exists(candidate))
            return candidate;
    }

    return QString();
}

bool ModelManager::isAvailable(const QString &modelId) const
{
    return !localPath(modelId).isEmpty();
}

bool ModelManager::onnxRuntimeAvailable()
{
#ifdef HAVE_ONNXRUNTIME
    return true;
#else
    return false;
#endif
}

QString ModelManager::onnxRuntimeVersion()
{
#ifdef HAVE_ONNXRUNTIME
    return QString::fromUtf8(OrtGetApiBase()->GetVersionString());
#else
    return QString();
#endif
}

bool ModelManager::isUsable(const QString &modelId, QString *reason) const
{
    const ModelSpec *spec = m_registry.model(modelId);
    if (!spec) {
        if (reason)
            *reason = tr("No model is registered under the id \"%1\".").arg(modelId);
        return false;
    }

    if (spec->runtime == ModelRuntime::OnnxRuntime && !onnxRuntimeAvailable() && !WorkPlace::isAway()) {
        if (reason)
            *reason = tr("%1 needs ONNX Runtime, which this build was compiled without. "
                         "See docs/AI_SETUP.md.")
                          .arg(spec->displayName);
        return false;
    }

    if (localPath(modelId).isEmpty()) {
        if (reason) {
            *reason = spec->isDownloadable()
                          ? tr("%1 has not been downloaded yet.").arg(spec->displayName)
                          : tr("%1 is not on disk. Point the Model Manager at the file.")
                                .arg(spec->displayName);
        }
        return false;
    }

    // Weights in a file of their own: without them the model cannot be loaded.
    const QString path = pathHere(modelId);
    for (const ModelSpec::ExtraFile &extra : spec->extraFiles) {
        if (!path.isEmpty() && (extra.fileName.endsWith(QLatin1String("_data")) || spec->needsAllFiles()) && !BundledModels::isEmbedded(path)
            && !QFileInfo::exists(QFileInfo(path).dir().filePath(extra.fileName))) {
            if (reason)
                *reason = tr("%1 lacks its file %2. Download it again.").arg(spec->displayName, extra.fileName);
            return false;
        }
    }

    if (reason)
        reason->clear();
    return true;
}

QString ModelManager::providerChoice() const
{
    const QString chosen = QSettings().value(QLatin1String(kProviderKey), QStringLiteral("auto")).toString();
    if (chosen == QLatin1String("auto"))
        return chosen;
    // A settings file from another build may name one that this one does not have.
    const ExecutionProvider provider = executionProviderFromString(chosen);
    if (chosen != QLatin1String("cpu") && (provider == ExecutionProvider::Cpu
                                           || !OnnxSession::availableProviders().contains(provider)))
        return QStringLiteral("auto");
    return executionProviderToString(provider);
}

void ModelManager::setProviderChoice(const QString &choice)
{
    QSettings().setValue(QLatin1String(kProviderKey), choice);
    if (choice != QLatin1String("auto")) {
        const ExecutionProvider provider = executionProviderFromString(choice);
        // Choosing a card is a request to try it, whatever happened before.
        if (provider != ExecutionProvider::Cpu && !GpuTrials::result(provider).usable())
            GpuTrials::instance().start(provider);
    }
    providerMayHaveChanged();
}

ExecutionProvider ModelManager::preferredProvider() const
{
    if (WorkPlace::isAway())
        return WorkPlace::provider();
    const QString choice = providerChoice();
    if (choice != QLatin1String("auto")) {
        const ExecutionProvider provider = executionProviderFromString(choice);
        return GpuTrials::result(provider).usable() ? provider : ExecutionProvider::Cpu;
    }
    for (ExecutionProvider provider : OnnxSession::availableProviders()) {
        if (GpuTrials::result(provider).state == GpuTrial::State::Works)
            return provider;
    }
    return ExecutionProvider::Cpu;
}

void ModelManager::tryGraphicsCards()
{
    if (providerChoice() != QLatin1String("cpu"))
        GpuTrials::instance().startWhereWanted();
}

void ModelManager::providerMayHaveChanged()
{
    const ExecutionProvider now = preferredProvider();
    if (now == m_provider)
        return;
    m_provider = now;
    emit preferredProviderChanged(now);
}

QString ModelManager::selectedModelId(ModelTask task) const
{
    QSettings settings;
    const QString stored = settings.value(settingsKeyForSelection(task)).toString();
    if (!stored.isEmpty() && m_registry.model(stored))
        return stored;

    // Nothing chosen (or the choice refers to a model that has since been
    // removed): prefer one that would actually run, and only then fall back to
    // the first entry so the UI has something to show and explain.
    const QVector<ModelSpec> candidates = m_registry.modelsForTask(task);
    for (const ModelSpec &spec : candidates) {
        if (isUsable(spec.id))
            return spec.id;
    }
    return candidates.isEmpty() ? QString() : candidates.first().id;
}

bool ModelManager::isSelectionChosen(ModelTask task) const
{
    const QString stored = QSettings().value(settingsKeyForSelection(task)).toString();
    return !stored.isEmpty() && m_registry.model(stored);
}

const ModelSpec *ModelManager::selectedModel(ModelTask task) const
{
    const QString id = selectedModelId(task);
    return id.isEmpty() ? nullptr : m_registry.model(id);
}

void ModelManager::setSelectedModelId(ModelTask task, const QString &modelId)
{
    const bool another = modelId != selectedModelId(task);
    // Written down also when it is in use already, picked by itself: a choice stays when more
    // models are here.
    QSettings settings;
    if (modelId.isEmpty())
        settings.remove(settingsKeyForSelection(task));
    else
        settings.setValue(settingsKeyForSelection(task), modelId);

    if (another)
        emit selectionChanged(task, modelId);
}

bool ModelManager::isDownloading(const QString &modelId) const
{
    return m_downloads.contains(modelId);
}

void ModelManager::use(const QString &modelId)
{
    const ModelSpec *spec = m_registry.model(modelId);
    if (!spec)
        return;
    setSelectedModelId(spec->task, modelId);
    const ModelSpec *other = m_registry.model(spec->companionId);
    if (other && isUsable(other->id))
        setSelectedModelId(other->task, other->id);
}

QString ModelManager::addServer(const QString &url, const QString &name, const QStringList &classes, bool outlines, QString *error)
{
    if (classes.isEmpty()) {
        *error = tr("Name the classes that the model knows.");
        return QString();
    }
    ModelSpec spec;
    spec.displayName = name.isEmpty() ? QUrl(url).authority() : name;
    spec.id = QStringLiteral("server-%1").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-hhmmss-zzz")));
    spec.family = QStringLiteral("server");
    spec.runtime = ModelRuntime::OpenCvDnn;      // nothing runs here, so ONNX Runtime is not needed
    spec.task = outlines ? ModelTask::Segmentation : ModelTask::Detection;
    spec.description = tr("Runs as a server at %1.").arg(url);
    spec.fileName = QStringLiteral("servers/%1.json").arg(spec.id);
    LabelSet set;
    set.id = spec.id;
    set.displayName = spec.displayName;
    set.classNames = classes;
    spec.labelSetId = set.id;
    const QString target = downloadDirectory() + QLatin1Char('/') + spec.fileName;
    if (!QDir().mkpath(QFileInfo(target).absolutePath())) {
        *error = tr("Could not write %1.").arg(QDir::toNativeSeparators(target));
        return QString();
    }
    ServerDetector::Address address;
    address.url = url;
    address.classNames = classes;
    address.outlines = outlines;
    if (!ServerDetector::write(target, address, error))
        return QString();
    m_registry.addUserLabelSet(set);
    if (!m_registry.addUserModel(spec, error)) {
        QFile::remove(target);
        return QString();
    }
    emit availabilityChanged(spec.id);
    use(spec.id);
    return spec.id;
}

QString ModelManager::addTrained(const QString &about, const QString &name, QString *error)
{
    QFile file(about);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = tr("There is no trained model at %1.").arg(QDir::toNativeSeparators(about));
        return QString();
    }
    const QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
    const QString onnx = QFileInfo(about).absoluteDir().filePath(QStringLiteral("model.onnx"));
    const QString task = json.value(QStringLiteral("task")).toString();
    const QString family = json.value(QStringLiteral("family")).toString();
    LabelSet set;
    for (const QJsonValue &one : json.value(QStringLiteral("classes")).toArray())
        set.classNames << one.toString();
    if (set.classNames.isEmpty() || (family != QLatin1String("rfdetr") && family != QLatin1String("classes")) || !QFileInfo::exists(onnx)) {
        *error = tr("This is no model that PicAnnotate has trained: model.json and model.onnx belong together.");
        return QString();
    }

    ModelSpec spec;
    spec.displayName = name.isEmpty() ? json.value(QStringLiteral("name")).toString(tr("My detector")) : name;
    QString slug;
    for (const QChar c : spec.displayName.toLower())
        slug += c.isLetterOrNumber() && c.unicode() < 128 ? c : QLatin1Char('-');
    spec.id = QStringLiteral("own-%1-%2").arg(slug.left(40), QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-hhmmss-zzz")));
    spec.family = family;
    spec.runtime = ModelRuntime::OnnxRuntime;
    spec.task = task == QLatin1String("classes") ? ModelTask::Classification
                : task == QLatin1String("outlines") ? ModelTask::Segmentation : ModelTask::Detection;
    spec.turnedBoxes = task == QLatin1String("turned");
    spec.severalClasses = !json.value(QStringLiteral("only_one")).toBool(true);
    spec.inputSize = QSize(json.value(QStringLiteral("width")).toInt(), json.value(QStringLiteral("height")).toInt());
    spec.license = json.value(QStringLiteral("license")).toString();
    const QJsonObject scores = json.value(QStringLiteral("scores")).toObject();
    QStringList numbers;
    for (const auto &[key, text] : {std::pair("ap", tr("AP %1")), std::pair("ap50", tr("AP50 %1")), std::pair("accuracy", tr("accuracy %1")), std::pair("f1", tr("F1 %1"))}) {
        const double value = scores.value(QLatin1String(key)).toDouble(-1.0);
        if (value >= 0.0)
            numbers << text.arg(100.0 * value, 0, 'f', 1);
    }
    spec.description = tr("Trained by you from RF-DETR or torchvision (%1), %2.%3").arg(json.value(QStringLiteral("base")).toString(),
                                                                                     json.value(QStringLiteral("trained")).toString().left(10),
                                                                                     numbers.isEmpty() ? QString() : QLatin1Char(' ') + numbers.join(QStringLiteral(", ")) + QLatin1Char('.'));
    if (family == QLatin1String("classes"))
        spec.description = tr("Trained by you for classes of images, from %1, %2.%3").arg(json.value(QStringLiteral("base")).toString(),
                                                                                      json.value(QStringLiteral("trained")).toString().left(10),
                                                                                      numbers.isEmpty() ? QString() : QLatin1Char(' ') + numbers.join(QStringLiteral(", ")) + QLatin1Char('.'));
    // The points of each class, by its number.
    if (task == QLatin1String("keypoints")) {
        spec.pointsOfClass.fill(0, set.classNames.size());
        for (const QJsonValue &one : json.value(QStringLiteral("keypoints")).toArray()) {
            QStringList points;
            for (const QJsonValue &point : one[QStringLiteral("points")].toArray())
                points << point.toString();
            QVector<QPair<int, int>> edges;
            for (const QJsonValue &edge : one[QStringLiteral("edges")].toArray())
                edges.append({edge.toArray().at(0).toInt(), edge.toArray().at(1).toInt()});
            const QString label = one[QStringLiteral("class")].toString();
            set.skeletons.insert(label, KeypointTemplate::fromNames(QString(), label, points, edges));
            if (const qsizetype index = set.classNames.indexOf(label); index >= 0)
                spec.pointsOfClass[index] = int(points.size());
        }
    }
    set.id = spec.id;
    set.displayName = spec.displayName;
    spec.labelSetId = set.id;
    spec.fileName = QStringLiteral("trained/%1.onnx").arg(spec.id);
    const QString target = downloadDirectory() + QLatin1Char('/') + spec.fileName;
    if (!QDir().mkpath(QFileInfo(target).absolutePath()) || !QFile::copy(onnx, target)) {
        *error = tr("Could not write %1.").arg(QDir::toNativeSeparators(target));
        return QString();
    }
    m_registry.addUserLabelSet(set);
    if (!m_registry.addUserModel(spec, error)) {
        QFile::remove(target);
        return QString();
    }
    emit availabilityChanged(spec.id);
    use(spec.id);
    return spec.id;
}

QStringList ModelManager::toDownload(const QString &modelId) const
{
    QStringList missing;
    if (const ModelSpec *spec = m_registry.model(modelId)) {
        for (const QString &id : {spec->id, spec->companionId}) {
            const ModelSpec *one = m_registry.model(id);
            if (one && one->isDownloadable() && !isUsable(id))
                missing.append(id);
        }
    }
    return missing;
}

ModelDownload *ModelManager::startDownload(const QString &modelId, QString *error)
{
    if (ModelDownload *existing = m_downloads.value(modelId))
        return existing;

    const ModelSpec *spec = m_registry.model(modelId);
    if (!spec) {
        if (error)
            *error = tr("No model is registered under the id \"%1\".").arg(modelId);
        return nullptr;
    }
    if (!spec->isDownloadable()) {
        if (error)
            *error = tr("%1 has no download URL. Use \"Locate file\" to point at a copy "
                        "you already have.")
                         .arg(spec->displayName);
        return nullptr;
    }

    // Where it is wanted. That computer may well have the faster line, too.
    RemoteLink *there = WorkPlace::link();
    const QString destination = QDir(downloadDirectory()).filePath(spec->fileName);
    auto *download = there ? new ModelDownload(*spec, there, this) : new ModelDownload(*spec, destination, m_network, this);
    m_downloads.insert(modelId, download);

    connect(download, &ModelDownload::finished, this,
            [this, modelId, download](bool ok, const QString &) {
                m_downloads.remove(modelId);
                if (ok && WorkPlace::isAway())
                    WorkPlace::instance().lookForModels();
                if (ok)
                    emit availabilityChanged(modelId);
                emit downloadsChanged();
                download->deleteLater();
            });
    connect(download, &ModelDownload::progress, this,
            [this, modelId](qint64 received, qint64 total) { emit downloadProgress(modelId, received, total); });

    // Not before the caller listens: where no folder can be made it ends at once, and whoever
    // waits for the end would wait for ever.
    QMetaObject::invokeMethod(download, &ModelDownload::start, Qt::QueuedConnection);
    emit downloadsChanged();
    return download;
}

void ModelManager::fetch(const QString &modelId, const QStringList &parts)
{
    if (m_fetches.contains(modelId))
        return;
    m_fetches.insert(modelId, {QString(), parts});
    fetchNext(modelId);
}

void ModelManager::fetchNext(const QString &modelId)
{
    const auto fetch = m_fetches.find(modelId);
    if (fetch == m_fetches.end())
        return;
    if (fetch->left.isEmpty()) {
        m_fetches.erase(fetch);
        // Whoever has no model for this task yet fetched this one to use it.
        const ModelSpec *wanted = m_registry.model(modelId);
        if (wanted && !isUsable(selectedModelId(wanted->task)))
            use(modelId);
        emit fetchEnded(modelId, QString(), false);
        return;
    }
    const QString part = fetch->left.takeFirst();
    fetch->now = part;
    QString error;
    ModelDownload *download = startDownload(part, &error);
    if (!download) {
        m_fetches.remove(modelId);
        emit fetchEnded(modelId, error, false);
        return;
    }
    connect(download, &ModelDownload::finished, this, [this, modelId, download](bool ok, const QString &why) {
        if (ok) {
            fetchNext(modelId);
        } else {
            m_fetches.remove(modelId);
            emit fetchEnded(modelId, why, download->wasCancelled());
        }
    });
}

QString ModelManager::fetching(const QString &modelId) const
{
    const auto fetch = m_fetches.constFind(modelId);
    return fetch != m_fetches.cend() ? fetch->now : m_downloads.contains(modelId) ? modelId : QString();
}

void ModelManager::cancelFetch(const QString &modelId)
{
    if (ModelDownload *download = m_downloads.value(fetching(modelId)))
        download->cancel();
}

QString ModelManager::fileStamp(const QString &path)
{
    const QFileInfo info(path);
    return QStringLiteral("%1|%2|%3|%4")
        .arg(RemoteModels::isPlaceholder(path) ? path : info.absoluteFilePath())
        .arg(info.size())
        .arg(info.lastModified().toMSecsSinceEpoch())
        .arg(WorkPlace::computerId());
}
