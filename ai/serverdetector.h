#ifndef SERVERDETECTOR_H
#define SERVERDETECTOR_H

#include "detector.h"

#include <QByteArray>
#include <QJsonValue>
#include <QStringList>

// A model that runs somewhere else, as a server of one's own. It speaks the protocol of
// Label Studio's "ML backends", so those that exist work here, and a new one is a page of
// Python (resources/modelserver). Its "model file" in the Model Manager is a small file
// with the address and the names of the classes.
//
// The server fetches the image itself, from a door that is open here for that one request
// and under a name that nobody can guess. Only servers on the own network are asked.
class ServerDetector : public Detector
{
public:
    // It runs where it runs.
    void setProvider(ExecutionProvider) override {}
    ExecutionProvider activeProvider() const override { return ExecutionProvider::Cpu; }
    bool load(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames, QString *error) override;
    QVector<Detection> detect(const cv::Mat &bgrImage, const DetectorOptions &options, QString *error) override;

    struct Address
    {
        QString url;             // "http://localhost:9090"
        QStringList classNames;
        bool outlines = false;
    };
    static bool write(const QString &path, const Address &address, QString *error);
    static Address read(const QString &path);

    // Whether a model server answers there; what it calls its model.
    static bool look(const QString &url, QString *model, QString *error);

    // What the servers read to know which kinds of labels are wanted: Label Studio's
    // description of a labelling window.
    static QString labelConfig(const Address &address);
    // One result of Label Studio, whose places are in percent of the image.
    static QVector<Detection> readResults(const QJsonValue &results, const QStringList &classNames, const cv::Size &image, const DetectorOptions &options, int *skipped);

private:
    struct Reply
    {
        int status = 0;
        QByteArray body;
        QString error;
    };
    // Sends, and meanwhile hands out `image` under `name` to who asks for it.
    static Reply request(const QString &url, const QByteArray &verb, const QByteArray &path, const QByteArray &body, const QByteArray &image, const QString &name, int seconds, quint16 port = 0);

    Address m_address;
};

#endif // SERVERDETECTOR_H
