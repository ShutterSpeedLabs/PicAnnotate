#include "progressrunner.h"

#include <QEventLoop>
#include <QProgressDialog>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <memory>

namespace ProgressRunner {

void run(QWidget *parent, const QString &title, const QString &label,
         const std::function<void(const Progress &)> &work)
{
    // Shared with the worker, which may outlive nothing here: run() waits for it.
    auto done = std::make_shared<std::atomic<int>>(0);
    auto total = std::make_shared<std::atomic<int>>(0);
    auto cancelled = std::make_shared<std::atomic<bool>>(false);

    const Progress progress = [done, total, cancelled](int d, int t) {
        done->store(d);
        total->store(t);
        return !cancelled->load();
    };

    QProgressDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.setLabelText(QString(label).arg(0).arg(0));
    dialog.setCancelButtonText(QObject::tr("Cancel"));
    dialog.setWindowModality(Qt::WindowModal);
    dialog.setAutoClose(false);
    dialog.setAutoReset(false);
    dialog.setMinimumDuration(400);   // quick jobs finish before it appears
    dialog.setRange(0, 0);

    QThread *thread = QThread::create([&work, &progress] { work(progress); });
    QEventLoop loop;
    QObject::connect(thread, &QThread::finished, &loop, &QEventLoop::quit);

    QTimer poll;
    poll.setInterval(100);
    QObject::connect(&poll, &QTimer::timeout, &dialog, [&] {
        const int t = total->load();
        if (t > 0) {
            dialog.setMaximum(t);
            dialog.setValue(std::min(done->load(), t));
            dialog.setLabelText(QString(label).arg(done->load()).arg(t));
        }
        if (dialog.wasCanceled() && !cancelled->load()) {
            cancelled->store(true);
            dialog.setLabelText(QObject::tr("Stopping..."));
        }
    });
    QObject::connect(&dialog, &QProgressDialog::canceled, &dialog,
                     [cancelled] { cancelled->store(true); });

    thread->start();
    poll.start();
    if (thread->isRunning())
        loop.exec();
    thread->wait();
    delete thread;
    poll.stop();
}

} // namespace ProgressRunner
