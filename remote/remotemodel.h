#ifndef REMOTEMODEL_H
#define REMOTEMODEL_H

#include "remotelink.h"

#include "../ai/inferencetypes.h"

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <opencv2/core.hpp>

#include <functional>
#include <optional>

struct LabelSet;
struct ModelSpec;

// The models of this computer, as another one has to know them.
//
// A window's own thread tells which file belongs to which model when it chooses one; the
// threads that then load it only know the file.
namespace RemoteModels {

// What stands for the file of a model that is only on the other computer.
QString placeholder(const QString &modelId);
bool isPlaceholder(const QString &path);

void remember(const ModelSpec &spec, const LabelSet *labels, const QString &path, bool pinned);
// The name that the other computer knows it by; empty for a file nobody told about.
QString idOf(const QString &path);

// Sends what the other side lacks for it: files, and the description of one of the user's
// own. Blocks. `progress` gets 0 to 1.
bool send(RemoteLink *link, const QString &id, QString *error);

} // namespace RemoteModels

// Sends one file in pieces, and goes on where it stopped before. Blocks.
bool sendRemoteFile(RemoteLink *link, const QString &path, const QString &to, const QString &name, const QString &sha256,
                    const std::function<bool(qint64 done, qint64 total)> &progress, QString *error);
// The fingerprint of a file; remembered for as long as it does not change.
QString sha256OfFile(const QString &path);

// One object on the other computer, such as a detector with its model loaded. The classes
// that run models have one of these instead of a network when work is done there, so that
// whoever uses them does not have to know.
//
// It outlives a broken connection: the question is asked again when the line is back, and
// where the helper has been started anew the model is loaded there again.
//
// Not thread-safe, like the classes that own it. Blocks, so not for a window's thread.
class RemoteModel
{
public:
    explicit RemoteModel(const QString &kind);
    ~RemoteModel();
    RemoteModel(const RemoteModel &) = delete;
    RemoteModel &operator=(const RemoteModel &) = delete;

    // `paths`: the files by their role ("encoder"), as this computer knows them.
    bool load(const QHash<QString, QString> &paths, const QJsonObject &about, QString *error);
    bool isLoaded() const { return m_loaded; }
    ExecutionProvider provider() const { return m_provider; }
    // What load() was answered.
    const QJsonObject &loaded() const { return m_answer; }

    // Asks for `what`. `images` by the names that `args` calls them by: "image" is the usual
    // one, "examples" is filled in as a list. Nothing with `error` set when it failed.
    std::optional<RemoteAnswer> ask(const QString &what, const QJsonObject &args, const cv::Mat &image, QString *error,
                                    const QVector<cv::Mat> &examples = {});
    // The same about an image that lies on that computer already, so that it does not have to
    // travel here and back. `small`: as SimilarImages makes it before CLIP looks at it.
    std::optional<RemoteAnswer> askFile(const QString &what, const QJsonObject &args, const QString &path, bool small, QString *error);
    // Whether models run on the computer that this file is on.
    static bool isBeside(const QString &path);

    // Called when the model had to be loaded there again, before the question is repeated:
    // brings back what the object knew, such as the image that SAM is on. False: it cannot.
    void setRestore(const std::function<bool(QString *)> &restore) { m_restore = restore; }

    // Sends an image that will be asked about soon, and does not wait.
    static void sendAhead(const cv::Mat &image);

    // How long a broken connection is waited for before a run gives up.
    static int s_patienceMs;

private:
    bool loadThere(QString *error);
    std::optional<RemoteAnswer> run(const QString &what, const QJsonObject &args, const cv::Mat &image, const QVector<cv::Mat> &examples, const QJsonObject &file, QString *error);

    QString m_kind;
    QString m_object;
    QString m_computer;                 // where it is
    QHash<QString, QString> m_ids;
    QJsonObject m_about;
    QJsonObject m_answer;
    ExecutionProvider m_provider = ExecutionProvider::Cpu;
    std::function<bool(QString *)> m_restore;
    qint64 m_turn = 0;
    bool m_loaded = false;
    bool m_restoring = false;
};

#endif // REMOTEMODEL_H
