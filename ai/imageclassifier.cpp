#include "imageclassifier.h"

#include "imageblob.h"
#include "modelmanager.h"
#include "onnxmetadata.h"
#include "patientframes.h"

#include "../core/project.h"
#include "../trackers/cvimageconvert.h"

#include "../core/fileio.h"
#include "../remote/codec.h"
#include "../remote/remotemodel.h"
#include "../remote/workplace.h"

#include <QJsonObject>
#include <QJsonArray>
#include <QThread>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>

bool ImageClassifier::load(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames, QString *error)
{
    unload();
    if (WorkPlace::isAway()) {
        auto there = std::make_shared<RemoteModel>(QStringLiteral("classifier"));
        if (!there->load({{QStringLiteral("model"), modelPath}}, {{"spec", spec.toJson()}, {"names", QJsonArray::fromStringList(classNames)}}, error))
            return false;
        m_there = there;
        m_names.clear();
        for (const QJsonValue &one : m_there->loaded()[QStringLiteral("names")].toArray())
            m_names << one.toString();
        return true;
    }
    if (!m_session.load(modelPath, m_provider, error))
        return false;
    const QVector<qint64> in = m_session.inputShapes().value(0), out = m_session.outputShapes().value(0);
    if (in.size() != 4 || out.size() != 2) {
        *error = QObject::tr("%1 is no model for classes of images: it should take one image and give one row of numbers.").arg(spec.displayName);
        m_session.unload();
        return false;
    }
    m_input = m_session.inputNames().first();
    const QHash<QString, QString> about = OnnxMetadata::read(modelPath);
    m_plain = spec.family != QLatin1String("classes") && !OnnxMetadata::classNames(about).isEmpty();
    m_alone = !spec.severalClasses;
    m_names = classNames.isEmpty() ? OnnxMetadata::classNames(about) : classNames;
    const int count = int(out.at(1));
    if (count > 0 && !m_names.isEmpty() && m_names.size() != count) {
        *error = QObject::tr("%1 has %2 classes, but %3 names are given for them.").arg(spec.displayName).arg(count).arg(m_names.size());
        m_session.unload();
        return false;
    }
    while (m_names.size() < count)
        m_names << QObject::tr("class %1").arg(m_names.size());
    if (in.at(2) > 0 && in.at(3) > 0)
        m_size = cv::Size(int(in.at(3)), int(in.at(2)));
    else if (spec.inputSize.isValid())
        m_size = cv::Size(spec.inputSize.width(), spec.inputSize.height());
    return true;
}

QVector<float> ImageClassifier::asShares(QVector<float> values, bool alone)
{
    if (values.isEmpty())
        return values;
    double sum = 0.0;
    bool shares = true;
    for (float value : std::as_const(values)) {
        shares = shares && value >= -1e-4f && value <= 1.0001f;
        sum += double(value);
    }
    if (shares && (!alone || std::fabs(sum - 1.0) < 0.02))
        return values;
    if (!alone) {
        for (float &value : values)
            value = 1.0f / (1.0f + std::exp(-value));
        return values;
    }
    const float most = *std::max_element(values.cbegin(), values.cend());
    double all = 0.0;
    for (float &value : values) {
        value = std::exp(value - most);
        all += double(value);
    }
    for (float &value : values)
        value = float(double(value) / all);
    return values;
}

void ImageClassifier::unload()
{
    m_there.reset();
    m_session.unload();
}

QVector<float> ImageClassifier::classifyFile(const QString &path, QString *error)
{
    if (!m_there)
        return classify(qImageToBgrMat(FileIO::readImage(path)), error);
    const auto answer = m_there->askFile(QStringLiteral("classify"), {}, path, false, error);
    return answer && !answer->parts.isEmpty() ? RemoteCodec::toFloats(answer->parts.first()) : QVector<float>();
}

QVector<float> ImageClassifier::classify(const cv::Mat &bgrImage, QString *error)
{
    if (bgrImage.empty()) {
        *error = QObject::tr("The frame could not be decoded.");
        return {};
    }
    if (m_there) {
        const auto answer = m_there->ask(QStringLiteral("classify"), {}, bgrImage, error);
        return answer && !answer->parts.isEmpty() ? RemoteCodec::toFloats(answer->parts.first()) : QVector<float>();
    }
    if (!m_session.isLoaded()) {
        *error = QObject::tr("The model is not loaded.");
        return {};
    }
    cv::Mat fitted;
    if (m_plain) {
        const int side = std::min(bgrImage.cols, bgrImage.rows);
        const cv::Mat middle = bgrImage(cv::Rect((bgrImage.cols - side) / 2, (bgrImage.rows - side) / 2, side, side));
        cv::resize(middle, fitted, m_size, 0, 0, side > m_size.width ? cv::INTER_AREA : cv::INTER_LINEAR);
    } else {
        const bool smaller = bgrImage.cols > m_size.width && bgrImage.rows > m_size.height;
        cv::resize(bgrImage, fitted, m_size, 0, 0, smaller ? cv::INTER_AREA : cv::INTER_LINEAR);
    }
    const Tensor pixels = m_plain ? ImageBlob::toNchwFloat(fitted, true)
                                  : ImageBlob::toNchwFloat(fitted, true, 255.0, cv::Scalar(0.485, 0.456, 0.406), cv::Scalar(0.229, 0.224, 0.225));
    QVector<Tensor> outputs;
    if (!m_session.run({{m_input, pixels}}, {m_session.outputNames().first()}, &outputs, error))
        return {};
    const std::vector<float> &row = outputs.first().f32;
    return asShares(QVector<float>(row.begin(), row.end()), m_alone);
}

// ---- over many images -------------------------------------------------------------------

void ImageClassWorker::configure(const ModelSpec &spec, const QString &path, const QStringList &names, int provider)
{
    QString error;
    m_classifier.setProvider(static_cast<ExecutionProvider>(provider));
    const bool ok = m_classifier.load(spec, path, names, &error);
    emit configured(m_classifier.classNames(), ok ? QString() : error.isEmpty() ? tr("The model could not be loaded.") : error);
}

void ImageClassWorker::classify(quint64 id, int frame, const cv::Mat &image)
{
    QString error;
    const QVector<float> shares = m_classifier.classify(image, &error);
    emit classified(id, frame, shares, error);
}

void ImageClassWorker::classifyFile(quint64 id, int frame, const QString &path)
{
    QString error;
    const QVector<float> shares = m_classifier.classifyFile(path, &error);
    emit classified(id, frame, shares, error);
}

void ImageClassWorker::release()
{
    m_classifier.unload();
}

ImageClassRun::ImageClassRun(Project *project, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_wanted(new PatientFrames(project, this))
{
    qRegisterMetaType<cv::Mat>("cv::Mat");
    qRegisterMetaType<ModelSpec>("ModelSpec");
    qRegisterMetaType<QVector<float>>("QVector<float>");
}

ImageClassRun::~ImageClassRun()
{
    if (m_thread) {
        m_thread->quit();
        m_thread->wait(20000);
    }
}

bool ImageClassRun::start(const QList<int> &frames, QString *error)
{
    const ModelManager &manager = ModelManager::instance();
    const ModelSpec *spec = manager.selectedModel(ModelTask::Classification);
    if (m_running) {
        *error = tr("A model run is already in progress.");
        return false;
    }
    if (!spec) {
        *error = tr("There is no model for classes of images yet. Train one with AI > Train a Detector, or add your own in the Model Manager.");
        return false;
    }
    if (!manager.isUsable(spec->id, error))
        return false;
    if (frames.isEmpty()) {
        *error = tr("There are no such images.");
        return false;
    }
    if (!m_thread) {
        m_thread = new QThread(this);
        m_worker = new ImageClassWorker;
        m_worker->moveToThread(m_thread);
        connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
        connect(m_worker, &ImageClassWorker::configured, this, [this](const QStringList &names, const QString &why) {
            if (!m_running)
                return;
            m_names = names;
            if (!why.isEmpty())
                stop(why);
            else
                next();
        });
        connect(m_worker, &ImageClassWorker::classified, this, [this](quint64 id, int frame, const QVector<float> &shares, const QString &why) {
            if (!m_running || id != m_id)
                return;
            if (PatientFrames::isUnreadable(why)) {
                m_wanted->leaveOut(frame);
                ++m_done;
                emit progress(m_done, int(m_frames.size()));
                next();
                return;
            }
            if (!why.isEmpty()) {
                stop(why);
                return;
            }
            Answer answer;
            answer.frame = frame;
            for (int i = 0; i < shares.size(); ++i)
                answer.classes.append({m_names.value(i), shares.at(i)});
            std::stable_sort(answer.classes.begin(), answer.classes.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
            m_answers.append(answer);
            ++m_done;
            emit progress(m_done, int(m_frames.size()));
            next();
        });
        m_thread->start();
    }
    m_frames = frames;
    m_answers.clear();
    m_done = 0;
    m_running = true;
    m_cancelled = false;
    m_wanted->begin([this] { next(); });
    emit started(int(frames.size()));
    QMetaObject::invokeMethod(m_worker, "configure", Qt::QueuedConnection, Q_ARG(ModelSpec, *spec), Q_ARG(QString, manager.localPath(spec->id)),
                              Q_ARG(QStringList, manager.registry().classNamesFor(*spec)), Q_ARG(int, int(manager.preferredProvider())));
    return true;
}

void ImageClassRun::next()
{
    while (m_running && !m_cancelled && m_done < m_frames.size()) {
        const int frame = m_frames.at(m_done);
        if (const QString path = m_project->isVideoSource() ? QString() : m_project->framePath(frame); !path.isEmpty() && RemoteModel::isBeside(path)) {
            QMetaObject::invokeMethod(m_worker, "classifyFile", Qt::QueuedConnection, Q_ARG(quint64, ++m_id), Q_ARG(int, frame), Q_ARG(QString, path));
            return;
        }
        const std::optional<QImage> image = m_wanted->read(frame);
        if (!image) {
            // The computer that it is on does not answer; this comes again by itself.
            if (!m_wanted->problem().isEmpty())
                stop(m_wanted->problem());
            return;
        }
        if (image->isNull()) {
            ++m_done;   // an image that cannot be read stops nothing
            continue;
        }
        QMetaObject::invokeMethod(m_worker, "classify", Qt::QueuedConnection, Q_ARG(quint64, ++m_id), Q_ARG(int, frame), Q_ARG(cv::Mat, qImageToBgrMat(*image)));
        m_project->frameCache().prefetch(m_frames.mid(m_done + 1, 2));
        return;
    }
    if (m_running)
        stop(QString());
}

void ImageClassRun::abort()
{
    m_answers.clear();   // they are about other images
    if (m_running)
        stop(tr("Stopped: a different source was opened."));
}

void ImageClassRun::release()
{
    if (!m_running && m_worker)
        QMetaObject::invokeMethod(m_worker, "release", Qt::QueuedConnection);
}

QString ImageClassRun::warning() const
{
    return m_wanted->said();
}

void ImageClassRun::stop(const QString &error)
{
    m_running = false;
    m_wanted->end();
    const QVector<Answer> answers = m_answers;
    m_answers.clear();
    emit finished(answers, error);
}
