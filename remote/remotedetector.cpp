#include "remotedetector.h"

#include "codec.h"

bool RemoteDetector::load(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames, QString *error)
{
    QString why;
    const bool ok = m_there.load({{QStringLiteral("model"), modelPath}}, {{"spec", spec.toJson()}, {"names", QJsonArray::fromStringList(classNames)}}, &why);
    if (!ok && error)
        *error = why;
    return ok;
}

QVector<Detection> RemoteDetector::read(const std::optional<RemoteAnswer> &answer)
{
    QVector<Detection> found;
    if (!answer)
        return found;
    m_warning = answer->data[QStringLiteral("warning")].toString();
    for (const QJsonValue &one : answer->data[QStringLiteral("found")].toArray())
        found.append(RemoteCodec::toDetection(one.toObject()));
    return found;
}

QVector<Detection> RemoteDetector::detectFile(const QString &path, const DetectorOptions &options, QString *error)
{
    // Examples are images of the window, which come along in the other way.
    if (!options.examples.isEmpty())
        return Detector::detectFile(path, options, error);
    QString why;
    const QVector<Detection> found = read(m_there.askFile(QStringLiteral("detect"), {{"options", RemoteCodec::fromOptions(options)}}, path, false, &why));
    if (!why.isEmpty() && error)
        *error = why;
    return found;
}

QVector<Detection> RemoteDetector::detect(const cv::Mat &bgrImage, const DetectorOptions &options, QString *error)
{
    QString why;
    QVector<Detection> found;
    if (bgrImage.empty()) {
        why = QObject::tr("The frame could not be decoded.");
    } else {
        QVector<cv::Mat> examples;
        for (const DetectionExample &one : options.examples)
            examples.append(one.image);
        found = read(m_there.ask(QStringLiteral("detect"), {{"options", RemoteCodec::fromOptions(options)}}, bgrImage, &why, examples));
    }
    if (!why.isEmpty() && error)
        *error = why;
    return found;
}
