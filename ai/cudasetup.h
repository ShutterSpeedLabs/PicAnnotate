#ifndef CUDASETUP_H
#define CUDASETUP_H

#include "modeldownload.h"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

class QNetworkAccessManager;

// Fetches what an NVIDIA card needs for CUDA: ONNX Runtime's part for it and NVIDIA's own
// libraries, about 1 GB. They are too large for the installers and good for nothing on
// other computers. NVIDIA's own CUDA, where somebody has installed it, has most of these
// libraries: they are used from there, and only the others are fetched. Everything is compared with fixed checksums (resources/ai/cuda.json)
// and goes into a folder of the user, so no administrator is needed.
class CudaSetup : public QObject
{
    Q_OBJECT

public:
    struct Package
    {
        QString name, url, sha256;
        qint64 bytes = 0;
        QStringList gives;       // names of libraries that an installed CUDA has as well, "*" at most
    };

    static CudaSetup &instance();

    // Why it is of no use here, for the user to read; empty when it is.
    static QString obstacle();
    // The same with everything given, for tests: `driver` as GraphicsCards has it.
    static QString obstacle(bool hasNvidia, const QString &driver, bool isThere, const QVector<Package> &packages);
    static QVector<Package> packages();
    // Those that nothing on this computer stands in for, and their size.
    static QVector<Package> lacking();
    static qint64 downloadBytes();
    // Where NVIDIA's CUDA of the same main version is installed, "" for nowhere, and its version.
    static QString installedFolder();
    static QString installedVersion();
    // The libraries of `package` in one of `folders`, in the order to load them; empty when one is not there.
    static QStringList standIns(const Package &package, const QStringList &folders);
    // Folders that may hold them; tests give their own.
    static QStringList libraryFolders();
    static QStringList s_folders;

    // What the fetched part in `folder` takes from an installed CUDA.
    static QStringList borrowed(const QString &folder);
    // False when what it takes from there has gone since, or did not work with it.
    static bool isWhole(const QString &folder);
    // The fetched part did not run with the installed CUDA: a whole set of its own is offered next.
    static void distrustInstalled();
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
    QVector<Package> m_fetched;       // now, while the others are taken from an installed CUDA
};

#endif // CUDASETUP_H
