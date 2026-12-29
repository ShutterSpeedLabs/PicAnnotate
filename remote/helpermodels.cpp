#include "helpermodels.h"

#include "codec.h"
#include "helperfiles.h"
#include "helperimages.h"

#include "../ai/clipclassifier.h"
#include "../ai/detector.h"
#include "../ai/imageclassifier.h"
#include "../ai/imageindex.h"
#include "../ai/modeldownload.h"
#include "../ai/modelmanager.h"
#include "../ai/patientframes.h"
#include "../ai/samsegmenter.h"
#include "../ai/samvideo.h"
#include "../ai/textreader.h"
#include "../core/fileio.h"
#include "../trackers/cvimageconvert.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QThread>
#include <QTimer>

namespace {

constexpr qint64 kForgottenMs = 20 * 60 * 1000;     // not used for so long: its memory is given back

} // namespace

struct HelperModels::Held
{
    qint64 used = 0;
    std::unique_ptr<Detector> detector;
    std::unique_ptr<SamSegmenter> sam;
    std::unique_ptr<SamVideo> video;
    std::unique_ptr<ClipClassifier> clip;
    std::unique_ptr<TextReader> reader;
    std::unique_ptr<ImageClassifier> classifier;
    // The last question and its answer. Asked again after a broken connection it must not be
    // done twice: a video would be a frame further.
    qint64 turn = -1;
    QJsonObject lastData;
    QVector<QByteArray> lastParts;
};

HelperModels::HelperModels(RemoteHelper *helper)
    : m_helper(helper)
    , m_thread(new QThread)
    , m_there(new QObject)
{
    HelperFiles::answer(helper);
    m_there->moveToThread(m_thread);
    m_thread->setObjectName(QStringLiteral("models"));
    m_thread->start();

    helper->handle(QStringLiteral("models"), [](const HelperCallPtr &call) {
        const ModelManager &manager = ModelManager::instance();
        QJsonArray ids;
        for (const ModelSpec &spec : manager.registry().allModels()) {
            if (manager.isUsable(spec.id))
                ids.append(spec.id);
        }
        call->answer({{"models", ids}});
    });
    helper->handle(QStringLiteral("model.load"), [this](const HelperCallPtr &call) { load(call); });
    helper->handle(QStringLiteral("model.run"), [this](const HelperCallPtr &call) { run(call); });
    helper->handle(QStringLiteral("model.release"), [this](const HelperCallPtr &call) {
        QMetaObject::invokeMethod(m_there, [this, object = call->text("object")] { m_held.remove(object); }, Qt::QueuedConnection);
        if (call->head().contains(QStringLiteral("id")))
            call->answer();
    });
    helper->handle(QStringLiteral("image"), [this](const HelperCallPtr &call) {
        // Sent ahead, before it is asked about. Read on the thread of the models, as it takes a while.
        QMetaObject::invokeMethod(m_there, [this, call] { m_helper->images().take(call->text("key"), call->part(0), call->text("kind")); }, Qt::QueuedConnection);
    });
    // A model of the user's own, whose file has come before.
    helper->handle(QStringLiteral("model.add"), [](const HelperCallPtr &call) {
        ModelManager &manager = ModelManager::instance();
        const ModelSpec spec = ModelSpec::fromJson(call->head()[QStringLiteral("spec")].toObject());
        const LabelSet labels = LabelSet::fromJson(call->head()[QStringLiteral("labels")].toObject());
        QString error;
        if (!spec.isValid() || !HelperFiles::isBelow(spec.fileName)) {
            call->refuse(QStringLiteral("path"), RemoteHelper::tr("This model cannot be taken in there."));
            return;
        }
        if (!labels.id.isEmpty())
            manager.registry().addUserLabelSet(labels);
        if (!manager.registry().model(spec.id) && !manager.registry().addUserModel(spec, &error)) {
            call->refuse(QStringLiteral("disk"), error);
            return;
        }
        call->answer();
    });
    helper->handle(QStringLiteral("model.fetch"), [this](const HelperCallPtr &call) { fetch(call); });
    helper->handle(QStringLiteral("model.fetch.cancel"), [this](const HelperCallPtr &call) {
        if (m_downloads.contains(call->text("model")))
            m_downloads.value(call->text("model"))->cancel();
    });

    // Once a card has been tried, everything that runs on the processor moves there: the other
    // side loads it again when it is told that it is gone.
    connect(&ModelManager::instance(), &ModelManager::preferredProviderChanged, this, &HelperModels::dropAll);
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this] {
        QMetaObject::invokeMethod(m_there, [this] {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            m_held.removeIf([now](const auto &one) { return now - one.value()->used > kForgottenMs; });
        }, Qt::QueuedConnection);
    });
    timer->start(60000);
}

HelperModels::~HelperModels()
{
    QMetaObject::invokeMethod(m_there, [this] { m_held.clear(); }, Qt::QueuedConnection);
    connect(m_thread, &QThread::finished, m_there, &QObject::deleteLater);
    QMetaObject::invokeMethod(m_there, [thread = m_thread] { thread->quit(); }, Qt::QueuedConnection);
    if (m_thread->wait(20000))
        delete m_thread;
}

void HelperModels::dropAll()
{
    QMetaObject::invokeMethod(m_there, [this] { m_held.clear(); }, Qt::QueuedConnection);
}

void HelperModels::load(const HelperCallPtr &call)
{
    // Models are looked up here, on the thread that new ones are added on.
    const ModelManager &manager = ModelManager::instance();
    const QJsonObject wanted = call->head()[QStringLiteral("models")].toObject();
    QHash<QString, QString> paths;
    QJsonArray missing;
    for (auto it = wanted.begin(); it != wanted.end(); ++it) {
        const QString id = it.value().toString();
        if (manager.isUsable(id))
            paths.insert(it.key(), manager.localPath(id));
        else
            missing.append(id);
    }
    if (!missing.isEmpty()) {
        call->refuse(QStringLiteral("models"), RemoteHelper::tr("The model is not on this computer yet."), {{"missing", missing}});
        return;
    }
    QMetaObject::invokeMethod(m_there, [this, call, paths] { loadThere(call, paths); }, Qt::QueuedConnection);
}

void HelperModels::loadThere(const HelperCallPtr &call, const QHash<QString, QString> &paths)
{
    const QString object = call->text("object");
    const QString kind = call->text("kind");
    const QJsonObject about = call->head()[QStringLiteral("about")].toObject();
    const QJsonObject ids = call->head()[QStringLiteral("models")].toObject();
    const ExecutionProvider provider = ModelManager::instance().preferredProvider();
    m_held.remove(object);      // its memory first: the new one may need all of it
    const auto held = std::make_shared<Held>();
    held->used = QDateTime::currentMSecsSinceEpoch();
    QString error;
    bool ok = false;
    QJsonObject data;
    ExecutionProvider runs = provider;
    const auto names = [&about] {
        QStringList list;
        for (const QJsonValue &one : about[QStringLiteral("names")].toArray())
            list << one.toString();
        return list;
    };
    if (kind == QLatin1String("detector")) {
        const ModelSpec spec = ModelSpec::fromJson(about[QStringLiteral("spec")].toObject());
        // One that asks yet another computer would only be a detour.
        if (spec.family == QLatin1String("server")) {
            call->refuse(QStringLiteral("kind"), RemoteHelper::tr("A model server is asked from the window's own computer."));
            return;
        }
        held->detector = Detector::forModel(spec);
        held->detector->setProvider(provider);
        ok = held->detector->load(spec, paths.value(QStringLiteral("model")), names(), &error);
        runs = held->detector->activeProvider();
    } else if (kind == QLatin1String("sam")) {
        held->sam = std::make_unique<SamSegmenter>();
        SamSegmenter::Config config;
        config.encoderId = ids[QStringLiteral("encoder")].toString();
        config.decoderId = ids[QStringLiteral("decoder")].toString();
        config.encoderPath = paths.value(QStringLiteral("encoder"));
        config.decoderPath = paths.value(QStringLiteral("decoder"));
        config.provider = provider;
        ok = held->sam->load(config, &error);
        runs = held->sam->activeProvider();
    } else if (kind == QLatin1String("video")) {
        held->video = std::make_unique<SamVideo>();
        SamVideo::Config config;
        config.modelId = ids[QStringLiteral("model")].toString();
        config.path = paths.value(QStringLiteral("model"));
        config.provider = provider;
        ok = held->video->load(config, &error);
        runs = held->video->activeProvider();
    } else if (kind == QLatin1String("clip")) {
        held->clip = std::make_unique<ClipClassifier>();
        ClipClassifier::Config config;
        config.imagePath = paths.value(QStringLiteral("image"));
        config.textPath = paths.value(QStringLiteral("text"));
        config.provider = provider;
        config.tokenizerDirectories = QStringList{QFileInfo(config.textPath).absolutePath()} + ModelManager::instance().searchPaths();
        ok = held->clip->load(config, &error);
        runs = held->clip->activeProvider();
    } else if (kind == QLatin1String("reader")) {
        held->reader = std::make_unique<TextReader>();
        TextReader::Config config;
        config.finderPath = paths.value(QStringLiteral("finder"));
        config.readerPath = paths.value(QStringLiteral("reader"));
        config.lettersPath = QFileInfo(config.readerPath).absolutePath() + QLatin1Char('/') + QFileInfo(config.readerPath).completeBaseName() + QStringLiteral(".yml");
        config.provider = provider;
        ok = held->reader->load(config, &error);
        runs = held->reader->activeProvider();
    } else if (kind == QLatin1String("classifier")) {
        held->classifier = std::make_unique<ImageClassifier>();
        held->classifier->setProvider(provider);
        ok = held->classifier->load(ModelSpec::fromJson(about[QStringLiteral("spec")].toObject()), paths.value(QStringLiteral("model")), names(), &error);
        data.insert(QStringLiteral("names"), QJsonArray::fromStringList(held->classifier->classNames()));
    } else {
        call->refuse(QStringLiteral("kind"), RemoteHelper::tr("The PicAnnotate there does not know this kind of model. Update it in AI > Computers."));
        return;
    }
    if (!ok) {
        call->refuse(QStringLiteral("model"), error);
        return;
    }
    m_held.insert(object, held);
    data.insert(QStringLiteral("provider"), executionProviderToString(runs));
    call->answer(data);
}

void HelperModels::run(const HelperCallPtr &call)
{
    QMetaObject::invokeMethod(m_there, [this, call] { runThere(call); }, Qt::QueuedConnection);
}

void HelperModels::runThere(const HelperCallPtr &call)
{
    const std::shared_ptr<Held> held = m_held.value(call->text("object"));
    if (!held) {
        // This helper is a new one, or it had to give the memory back.
        call->refuse(QStringLiteral("unknown"), RemoteHelper::tr("The model has to be loaded there again."));
        return;
    }
    held->used = QDateTime::currentMSecsSinceEpoch();
    const qint64 turn = call->head()[QStringLiteral("turn")].toInteger(-1);
    if (turn >= 0 && turn == held->turn) {
        call->answer(held->lastData, held->lastParts);
        return;
    }

    // Images that came along, and those that are here already.
    QHash<QString, cv::Mat> images;
    int part = 0;
    for (const QJsonValue &value : call->head()[QStringLiteral("images")].toArray()) {
        const QString key = value[QStringLiteral("key")].toString();
        // One that lies on this computer: read as the window would have read it.
        if (const QString path = value[QStringLiteral("file")].toString(); !path.isEmpty()) {
            QImage read = FileIO::readImage(path);
            if (value[QStringLiteral("small")].toBool())
                read = SimilarImages::small(read);
            if (read.isNull()) {
                // Not the model's fault: a run goes on with the next image.
                call->refuse(QStringLiteral("unreadable"), PatientFrames::unreadable(path));
                return;
            }
            images.insert(key, qImageToBgrMat(read));
            continue;
        }
        if (const QString kind = value[QStringLiteral("kind")].toString(); !kind.isEmpty()) {
            if (!m_helper->images().take(key, call->part(part++), kind)) {
                // Read here it has other pixels than there, so the pixels themselves have to come.
                call->refuse(QStringLiteral("pixels"), RemoteHelper::tr("The image arrived changed."), {{"key", key}});
                return;
            }
        }
        images.insert(key, m_helper->images().find(key));
        if (images.value(key).empty()) {
            call->refuse(QStringLiteral("image"), RemoteHelper::tr("The image is not there."), {{"key", key}});
            return;
        }
    }
    const QString what = call->text("what");
    const QJsonObject args = call->head()[QStringLiteral("args")].toObject();
    const cv::Mat image = images.value(args[QStringLiteral("image")].toString());
    QString error;
    QJsonObject data;
    QVector<QByteArray> parts;
    ExecutionProvider runs = ExecutionProvider::Cpu;
    const auto rectOf = [&args] { return RemoteCodec::toRect(args[QStringLiteral("box")]); };

    if (held->detector && what == QLatin1String("detect")) {
        DetectorOptions options = RemoteCodec::toOptions(args[QStringLiteral("options")].toObject());
        const QJsonArray examples = args[QStringLiteral("examples")].toArray();
        for (qsizetype i = 0; i < options.examples.size(); ++i)
            options.examples[i].image = images.value(examples.at(i).toString());
        QJsonArray found;
        for (const Detection &one : held->detector->detect(image, options, &error))
            found.append(RemoteCodec::fromDetection(one));
        data = {{"found", found}, {"warning", held->detector->warning()}};
        runs = held->detector->activeProvider();
    } else if (held->sam) {
        if (what == QLatin1String("image"))
            held->sam->setImage(image, &error);
        else if (!held->sam->hasImage())
            call->refuse(QStringLiteral("unknown"), RemoteHelper::tr("SAM has to look at the image there again."));
        else if (what == QLatin1String("segment"))
            data = RemoteCodec::fromResult(held->sam->segment(RemoteCodec::toPrompt(args[QStringLiteral("prompt")].toObject()), args[QStringLiteral("epsilon")].toDouble(), &error));
        else if (what == QLatin1String("outline"))
            data = RemoteCodec::fromResult(held->sam->outlineOf(rectOf(), &error));
        if (what != QLatin1String("image") && !held->sam->hasImage())
            return;
        runs = held->sam->activeProvider();
    } else if (held->video) {
        SamVideo::Outcome outcome;
        if (what == QLatin1String("begin"))
            held->video->begin(args[QStringLiteral("frames")].toInt());
        else if (what == QLatin1String("look"))
            held->video->look(image, &error);
        else if (what == QLatin1String("add"))
            held->video->add(rectOf(), RemoteCodec::toPoints(args[QStringLiteral("outline")]), &outcome, &error);
        else if (what == QLatin1String("follow"))
            held->video->follow(args[QStringLiteral("which")].toInt(), &outcome, &error);
        else if (what == QLatin1String("forget"))
            held->video->forget(args[QStringLiteral("which")].toInt());
        data = RemoteCodec::fromOutcome(outcome);
        runs = held->video->activeProvider();
    } else if (held->clip) {
        const auto scores = [&data](const QVector<ClipClassifier::Score> &list) {
            QJsonArray out;
            for (const ClipClassifier::Score &one : list) {
                out.append(QJsonObject{{"label", one.labelId}, {"name", one.className}, {"similarity", double(one.similarity)},
                                       {"probability", double(one.probability)}, {"confidence", double(one.confidence)}});
            }
            data.insert(QStringLiteral("scores"), out);
        };
        if (what == QLatin1String("candidates")) {
            QVector<ClipClassifier::Candidate> list;
            for (const QJsonValue &one : args[QStringLiteral("candidates")].toArray())
                list.append({one[QStringLiteral("label")].toInt(), one[QStringLiteral("name")].toString()});
            held->clip->setCandidates(list, &error);
        } else if (what == QLatin1String("region")) {
            held->clip->setContextMargin(args[QStringLiteral("margin")].toDouble());
            scores(held->clip->classifyRegion(image, rectOf(), &error));
        } else if (what == QLatin1String("crop")) {
            scores(held->clip->classifyCrop(image, &error));
        } else if (what == QLatin1String("embed") || what == QLatin1String("embed-name")) {
            const auto vector = what == QLatin1String("embed") ? held->clip->embedImage(image, &error) : held->clip->embedClassName(args[QStringLiteral("name")].toString(), &error);
            if (vector)
                parts.append(RemoteCodec::fromFloats(*vector));
        }
        runs = held->clip->activeProvider();
    } else if (held->reader && what == QLatin1String("read")) {
        TextReader::Options options;
        options.leastScore = args[QStringLiteral("least")].toDouble();
        options.longestSide = args[QStringLiteral("longest")].toInt();
        QJsonArray lines;
        for (const TextReader::Line &one : held->reader->read(image, options, &error))
            lines.append(QJsonObject{{"corners", RemoteCodec::fromPoints(one.corners)}, {"text", one.text}, {"score", one.score}});
        data = {{"lines", lines}};
        runs = held->reader->activeProvider();
    } else if (held->classifier && what == QLatin1String("classify")) {
        parts.append(RemoteCodec::fromFloats(held->classifier->classify(image, &error)));
    }
    if (!error.isEmpty()) {
        call->refuse(QStringLiteral("model"), error);
        return;
    }
    data.insert(QStringLiteral("provider"), executionProviderToString(runs));
    held->turn = turn;
    held->lastData = data;
    held->lastParts = parts;
    call->answer(data, parts);
}

void HelperModels::fetch(const HelperCallPtr &call)
{
    ModelManager &manager = ModelManager::instance();
    const QString id = call->text("model");
    QString error;
    ModelDownload *download = manager.startDownload(id, &error);
    if (!download) {
        call->refuse(QStringLiteral("model"), error);
        return;
    }
    const QString what = QStringLiteral("fetch ") + id;
    m_downloads.insert(id, download);
    QStringList files{download->destinationPath()};
    for (const ModelSpec::ExtraFile &extra : download->spec().extraFiles)
        files << QFileInfo(download->destinationPath()).dir().filePath(extra.fileName);
    m_helper->setBusy(what, true);
    connect(download, &ModelDownload::progress, this, [this, call, id](qint64 received, qint64 total) {
        m_helper->tell(call->session(), {{"event", "fetch"}, {"model", id}, {"received", received}, {"total", total}});
    });
    connect(download, &ModelDownload::finished, this, [this, call, what, id, files](bool ok, const QString &why) {
        m_downloads.remove(id);
        m_helper->setBusy(what, false);
        if (ok)
            HelperFiles::noteBrought(files);
        if (ok)
            call->answer();
        else
            call->refuse(QStringLiteral("model"), why);
    });
}
