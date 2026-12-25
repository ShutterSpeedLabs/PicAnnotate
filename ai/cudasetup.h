#ifndef CUDASETUP_H
#define CUDASETUP_H

#include "modeldownload.h"

#include <QObject>
#include <QString>
#include <QVector>

class QNetworkAccessManager;

// Fetches what an NVIDIA card needs for CUDA: ONNX Runtime's part for it and NVIDIA's own
// libraries, about 1 GB. They are too large for the installers and good for nothing on
// other computers. Everything is compared with fixed checksums (resources/ai/cuda.json)
// and goes into a folder of the user, so no administrator is needed.
class CudaSetup : public QObject
{
    Q_OBJECT

public:
    struct Package { QString name, url, sha256; qint64 bytes = 0; };

    static CudaSetup &instance();

    // Why it is of no use here, for the user to read; empty when it is.
    static QString obstacle();
    // The same with everything given, for tests: `driver` as GraphicsCards has it.
    static QString obstacle(bool hasNvidia, const QString &driver, bool isThere, const QVector<Package> &packages);
    static QVector<Package> packages();
    static qint64 downloadBytes();
    // Where they go: .../gpu-SET/cuda. Every set of versions has a folder of its own, so
    // that a newer program never mixes them or replaces what is in use.
    static QString folder();

    // NVIDIA's own number of a driver ("610.17"), from Windows' ("32.0.16.1017") or as it is.
    static double nvidiaDriver(const QString &version);
    static double leastDriver();          // the oldest that this CUDA works with

    // How start() gets to the internet; empty is this computer's usual way.
    void setWay(const ModelDownload::Way &way);

    void start();
    void cancel();
    bool isRunning() const { return m_running; }

    // Unpacks one package into `target`: its libraries and licences only, all side by side.
    static bool unpack(const QString &archive, const QString &target, QString *error);

signals:
    void progress(qint64 received, qint64 total);
    void unpacking();
    void finished(bool ok, const QString &error);

private:
    CudaSetup();
    void unpackAll();
    void done(bool ok, const QString &error);

    QNetworkAccessManager *m_network;
    ModelDownload::Way m_way;
    ModelDownload *m_download = nullptr;
    bool m_running = false;
};

#endif // CUDASETUP_H
