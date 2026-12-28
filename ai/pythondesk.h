#ifndef PYTHONDESK_H
#define PYTHONDESK_H

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>

class QProcess;
class QTemporaryDir;

// Which Pythons this computer has, and which one trainings use. The window asks it for its own
// computer, and the helper for one that does the work of a window elsewhere: the same questions
// and the same answers, in JSON.
//
// python.list     {"found": [...], "chosen": {...}, "used": {...}, "searching", "at", "searched", "installing": {...}}
// python.search   goes through all drives, beside everything else; what it finds is kept
// python.stop     ends that, or an installation
// python.choose   {"detectors", "path"}: "" goes back to what PicAnnotate finds by itself
// python.plan     {"detectors", "path"}: what an installation of the lacking packages would change
// python.install  the same, and does it. PyTorch stays as it is where there is one
class PythonDesk : public QObject
{
    Q_OBJECT
public:
    using Done = std::function<void(const QJsonObject &answer, const QString &error)>;

    static PythonDesk &instance();
    ~PythonDesk() override;

    static bool isMine(const QString &op) { return op.startsWith(QLatin1String("python.")); }
    // `done` is called once, unless `context` has gone before.
    void answer(const QJsonObject &question, QObject *context, const Done &done);
    bool isBusy() const { return m_searching || m_process; }

    // For tests: only these drives, and nothing of the usual places.
    static QStringList s_drives;

signals:
    void busyChanged(bool busy);

private:
    PythonDesk();
    void list(QObject *context, const Done &done);
    void search();
    void plan(const QString &path, bool detectors, QObject *context, const Done &done);
    QString install(const QString &path, bool detectors);
    QString script();         // a copy of make_environment.py; empty when it could not be written

    std::shared_ptr<std::atomic_bool> m_stop;
    bool m_searching = false;
    QString m_at;
    QProcess *m_process = nullptr;
    QJsonObject m_installing;
    std::unique_ptr<QTemporaryDir> m_folder;
};

#endif // PYTHONDESK_H
