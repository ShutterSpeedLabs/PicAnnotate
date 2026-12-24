#ifndef REMOTEDETECTOR_H
#define REMOTEDETECTOR_H

#include "remotemodel.h"

#include "../ai/detector.h"

// A detector that is on another computer. Which kind it is only matters there.
class RemoteDetector : public Detector
{
public:
    void setProvider(ExecutionProvider) override {}    // the other side knows its card
    ExecutionProvider activeProvider() const override { return m_there.provider(); }
    bool load(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames, QString *error) override;
    QVector<Detection> detect(const cv::Mat &bgrImage, const DetectorOptions &options, QString *error) override;
    QVector<Detection> detectFile(const QString &path, const DetectorOptions &options, QString *error) override;

private:
    QVector<Detection> read(const std::optional<RemoteAnswer> &answer);

    RemoteModel m_there{QStringLiteral("detector")};
};

#endif // REMOTEDETECTOR_H
