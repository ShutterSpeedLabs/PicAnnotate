#ifndef VLMFINDER_H
#define VLMFINDER_H

#include "chatserver.h"

#include "../core/prediction.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QStringList>

#include <memory>

class PredictionStore;
class Project;

// Boxes and classes of images from a vision-language model, on the own network or at a
// service. What it finds are predictions, for the user to accept.
namespace VlmFinder {

// How a model counts places. All count from 0 to 1000 over the image, whatever its size.
enum class Form {
    Google,     // "box_2d": top, left, bottom, right; as Gemini and Gemma were taught
    Qwen,       // "bbox_2d": left, top, right, bottom; as Qwen3-VL was taught
    Asked       // as Qwen's, for models whose makers name no form of their own
};
Form formOf(const QString &model);
// What to expect of its boxes, for the user; empty for those that were taught to.
QString warningFor(const QString &model);

ChatServer::Request boxesRequest(const QImage &image, const QStringList &classes, const QString &about, Form form);
// `problem` says why nothing could be read, or what was left out. Of an answer that breaks off, the
// objects before that. `unread`: nothing could be read, which is not the same as nothing there.
QVector<Prediction> readBoxes(const QString &answer, const QSize &image, const QStringList &classes, const QString &modelId, QString *problem, bool *unread = nullptr);

ChatServer::Request classesRequest(const QImage &image, const QStringList &classes, bool onlyOne, const QString &about);
QStringList readClasses(const QString &answer, const QStringList &classes, bool onlyOne, QString *problem, bool *unread = nullptr);

} // namespace VlmFinder

// Asks about many images, some at once.
class VlmFindRun : public QObject
{
    Q_OBJECT
public:
    struct Setup
    {
        ChatServer::Settings server;
        bool boxes = true;          // else classes of the images
        QStringList classes;
        bool onlyOne = true;
        QString about;
    };
    struct Summary
    {
        int images = 0;
        int found = 0;
        int failed = 0;
        QStringList problems;
        QString error;              // it ended early because of this
        bool stopped = false;
        qint64 tokensRead = 0, tokensWritten = 0;
        double cost = 0.0;
    };

    VlmFindRun(Project *project, PredictionStore *store, QObject *parent = nullptr);
    ~VlmFindRun() override;

    bool start(const QList<int> &frames, const Setup &setup, QString *error);
    void stop();
    bool isRunning() const { return m_running; }
    const Summary &summary() const { return m_summary; }
    const Setup &setup() const { return m_setup; }
    // Classes that the images got, when it asked for those.
    const QHash<int, QStringList> &imageClasses() const { return m_classes; }

signals:
    void started(int frames);
    void progress(int done, int total);
    void finished();

private:
    void next();
    void end();

    Project *m_project;
    PredictionStore *m_store;
    ChatServer *m_server;
    Setup m_setup;
    Summary m_summary;
    QHash<int, QStringList> m_classes;
    QList<int> m_queue;
    QList<QPointer<ChatCall>> m_calls;
    int m_total = 0;
    int m_working = 0;
    int m_inARow = 0;            // failures without a success between
    int m_unreadInARow = 0;      // answers that could not be read
    quint64 m_run = 0;
    bool m_running = false;
};

#endif // VLMFINDER_H
