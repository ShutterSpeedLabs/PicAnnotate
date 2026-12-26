#ifndef MODELMANAGER_H
#define MODELMANAGER_H

#include "modelregistry.h"
#include "modelspec.h"

#include <QObject>
#include <QString>
#include <QStringList>

class ModelDownload;
class QNetworkAccessManager;

// Everything about model *files*: where they are, whether they are there yet,
// how to fetch one, and which of them the user has picked for each job.
//
// Application-wide because the choice of detector is a property of the session
// rather than of one dialog — the canvas, the batch runner and the ingest wizard
// all have to agree on which model is in play.
class ModelManager : public QObject
{
    Q_OBJECT
public:
    static ModelManager &instance();

    ModelRegistry &registry() { return m_registry; }
    const ModelRegistry &registry() const { return m_registry; }

    // ---- locating files -----------------------------------------------------

    // Absolute path of a model's file, or an empty string when it is not on disk
    // anywhere the manager looks. While work is done on another computer (see WorkPlace), a
    // model that is only there has something that stands for its file.
    QString localPath(const QString &modelId) const;
    // The same for this computer alone.
    QString pathHere(const QString &modelId) const;
    bool isAvailable(const QString &modelId) const;

    // Directories searched, in priority order, for the Model Manager to show.
    QStringList searchPaths() const;

    // Path plus size and modification time, and where work is done: changes when the file at
    // a path is replaced, so an engine knows to reload even though the path is the same.
    static QString fileStamp(const QString &path);

    // Where downloads land: a writable per-user location, so the app does not
    // need to be installed somewhere writable to fetch a model.
    static QString downloadDirectory();
    static QString programDirectory();   // that came with the program

    // Pins a model to a file the user chose by hand. Takes priority over both
    // search directories, which is how a custom re-export shadows a stock model.
    void setUserPath(const QString &modelId, const QString &absolutePath);
    QString userPath(const QString &modelId) const;
    void clearUserPath(const QString &modelId);

    // ---- what this build can actually run -----------------------------------

    // False when the app was built without ONNX Runtime, in which case models
    // needing it are listed but cannot be loaded. The UI uses this to explain
    // why rather than failing at load time with something cryptic.
    static bool onnxRuntimeAvailable();
    static QString onnxRuntimeVersion();

    // A model is usable when its file is present *and* its runtime is in this
    // build. Both halves are reported separately so the reason can be shown.
    bool isUsable(const QString &modelId, QString *reason = nullptr) const;

    // Where the user wants models to run: "auto", or the name of a provider.
    QString providerChoice() const;
    // Asking for a card that has not been tried yet has it tried first.
    void setProviderChoice(const QString &choice);
    // Where they do run: a card only after it was found to work (see GpuTrials).
    ExecutionProvider preferredProvider() const;
    // Tries the cards that automatic choice could use. Once the window is there.
    void tryGraphicsCards();

    // ---- the model chosen for each job --------------------------------------

    // Id of the model selected for a task, falling back to the first usable
    // catalogue entry for that task when nothing has been chosen yet.
    QString selectedModelId(ModelTask task) const;
    // Whether somebody chose it. Otherwise it may be another one as soon as more are here.
    bool isSelectionChosen(ModelTask task) const;
    const ModelSpec *selectedModel(ModelTask task) const;
    void setSelectedModelId(ModelTask task, const QString &modelId);

    // Selects a model for its task, and the other half of it where it has one: an image
    // encoder of SAM or CLIP works with its own partner only.
    void use(const QString &modelId);

    // Takes in a model that PicAnnotate's training made: `about` is its model.json, with
    // model.onnx beside it. The file is copied, so the training folder can go. Returns its
    // id and selects it for its task; empty with `error` set when it cannot be taken.
    QString addTrained(const QString &about, const QString &name, QString *error);
    // A model that runs as a server on the own network (see ServerDetector).
    QString addServer(const QString &url, const QString &name, const QStringList &classes, bool outlines, QString *error);

    // ---- downloading --------------------------------------------------------

    // What has to be fetched to use a model: it and its other half, where they are not
    // here yet and can be downloaded.
    QStringList toDownload(const QString &modelId) const;

    // Starts fetching a model into downloadDirectory(). The returned object is
    // owned by the manager and deletes itself once finished; nothing if the
    // model is unknown or has no download URL (see `error`).
    ModelDownload *startDownload(const QString &modelId, QString *error);
    bool isDownloading(const QString &modelId) const;

    // Fetches `parts` (see toDownload()) one after the other to use the model, whether or not
    // a window still looks on. When its task had no model that can be used, it gets this one.
    // fetchEnded() tells how it went.
    void fetch(const QString &modelId, const QStringList &parts);
    // Which part is being downloaded for a model right now: itself or its other half. Empty
    // when none is.
    QString fetching(const QString &modelId) const;
    void cancelFetch(const QString &modelId);

signals:
    // A model's file appeared, moved or was removed.
    void availabilityChanged(const QString &modelId);

    // The model chosen for a task changed; engines drop their loaded session.
    void selectionChanged(ModelTask task, const QString &modelId);

    void preferredProviderChanged(ExecutionProvider provider);

    // A download began or ended, whoever asked for it.
    void downloadsChanged();
    void downloadProgress(const QString &modelId, qint64 received, qint64 total);
    // `error` is empty when all of it is there.
    void fetchEnded(const QString &modelId, const QString &error, bool cancelled);

private:
    ModelManager();
    void providerMayHaveChanged();
    void fetchNext(const QString &modelId);

    ExecutionProvider m_provider = ExecutionProvider::Cpu;   // as last told to others
    QString settingsKeyForPath(const QString &modelId) const;
    QString settingsKeyForSelection(ModelTask task) const;

    ModelRegistry m_registry;
    QNetworkAccessManager *m_network = nullptr;
    QHash<QString, ModelDownload *> m_downloads;
    struct Fetch
    {
        QString now;
        QStringList left;       // after that one
    };
    QHash<QString, Fetch> m_fetches;    // by the model that is wanted
};

#endif // MODELMANAGER_H
