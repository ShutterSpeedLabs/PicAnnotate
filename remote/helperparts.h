#ifndef HELPERPARTS_H
#define HELPERPARTS_H

#include "helper.h"
#include "../ai/modeldownload.h"

#include <QJsonObject>
#include <QObject>
#include <QStringList>

#include <functional>

class HelperWeb;
class QNetworkAccessManager;
class QNetworkReply;
class QProcess;

// What this computer has and lacks for PicAnnotate's work: NVIDIA's driver, CUDA, Python with
// PyTorch, Ollama and a model for it. It installs what the window asks for, one after the
// other, without an administrator, and goes on when the connection breaks. What needs one is
// left to a terminal of the person's (see RemoteParts).
//
// parts.look     what there is
// parts.install  begins; {"what": [...], "model", "through": through the window's internet}
// parts.state    how far it is, and what came of it; {"lead": whose}: this window's computer leads to
//                the internet from now on, also after a break of the line
// parts.cancel   ends it
class HelperParts : public QObject
{
    Q_OBJECT
public:
    explicit HelperParts(RemoteHelper *helper);

    static QJsonObject programs();       // resources/remote/programs.json
    static QString systemName();         // "windows", "linux", "mac"
    // The model for drafts that fits: {"name", "bytes", "least_gb"}. `cardGb` is 0 without a
    // card that Ollama can use for sure.
    static QJsonObject modelFor(double cardGb);
    static double memoryGb();            // of the computer
    // "qwen3.8:27b", and nothing that a shell would read otherwise.
    static bool isModelName(const QString &name);

private:
    struct Looking;

    void look(const HelperCallPtr &call);
    void install(const HelperCallPtr &call);
    void next();
    void finish(bool ok, const QString &error = {});
    void say(const QString &text, double share = -1.0);

    void installCuda();
    void installPython(bool detectors);
    void makeEnvironment(bool detectors, const QString &python);
    void installOllama();
    void startOllama();
    void installModel();

    ModelDownload::Way way() const;      // through the window's internet, where that was asked for
    void fetch(const QJsonObject &file, const std::function<void(const QString &path)> &done);
    // `line` gets what it writes, line by line.
    void run(const QString &program, const QStringList &arguments, const std::function<void(const QString &line)> &line, const std::function<void(int code, const QString &said)> &done);
    void askOllama(const std::function<void(const QString &version, const QStringList &models)> &done);

    RemoteHelper *m_helper;
    HelperWeb *m_web;
    QNetworkAccessManager *m_network;       // for downloads
    QNetworkAccessManager *m_here;          // of this computer itself

    QStringList m_queue;
    QString m_part, m_model;
    bool m_running = false, m_cancelled = false, m_dry = false, m_again = false, m_webKept = false, m_fetchPython = false;
    quint16 m_through = 0;       // the port of the window's internet, where that was asked for
    QString m_text;
    double m_share = -1.0;
    QJsonObject m_results;
    ModelDownload *m_download = nullptr;
    QProcess *m_process = nullptr;
    QNetworkReply *m_reply = nullptr;
};

#endif // HELPERPARTS_H
