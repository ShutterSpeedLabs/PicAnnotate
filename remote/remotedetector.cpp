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
        if (const auto answer = m_there.ask(QStringLiteral("detect"), {{"options", RemoteCodec::fromOptions(options)}}, bgrImage, &why, examples)) {
            m_warning = answer->data[QStringLiteral("warning")].toString();
            for (const QJsonValue &one : answer->data[QStringLiteral("found")].toArray())
                found.append(RemoteCodec::toDetection(one.toObject()));
        }
    }
    if (!why.isEmpty() && error)
        *error = why;
    return found;
}
