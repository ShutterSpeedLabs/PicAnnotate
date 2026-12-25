#include "progressrunner.h"

#include <QApplication>
#include <QCloseEvent>
#include <QEventLoop>
#include <QPointer>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPushButton>
#include <QThread>
#include <QTimer>
#include <QVector>
#include <QWindow>

#include <atomic>
#include <memory>

namespace {

// Drops all input to the windows that are to be seen when the work begins. The dialog does that as
// well, but only while it is shown, and it is not shown for quick work. Windows that come later,
// such as the dialog itself or a message, are not concerned.
class NoInput : public QObject
{
public:
    NoInput()
    {
        for (QWidget *window : QApplication::topLevelWidgets()) {
            if (window->isVisible())
                m_windows.append(window);
        }
        qApp->installEventFilter(this);
    }
    ~NoInput() override { qApp->removeEventFilter(this); }

    bool eventFilter(QObject *object, QEvent *event) override
    {
        switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick:
        case QEvent::MouseMove:
        case QEvent::Wheel:
        case QEvent::KeyPress:
        case QEvent::KeyRelease:
        case QEvent::ContextMenu:
        case QEvent::TabletPress:
        case QEvent::TabletMove:
        case QEvent::TabletRelease:
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd:
        case QEvent::DragEnter:
        case QEvent::DragMove:
        case QEvent::Drop:
        case QEvent::Close:
            // From a person, not from the program itself.
            if (!event->spontaneous())
                return false;
            break;
        case QEvent::Shortcut:
            break;
        default:
            return false;
        }
        if (!isHeld(object))
            return false;
        event->ignore();
        return true;
    }

private:
    bool isHeld(QObject *object) const
    {
        if (object->isWindowType()) {
            QWindow *window = static_cast<QWindow *>(object);
            while (window->parent())
                window = window->parent();
            for (const QPointer<QWidget> &one : m_windows) {
                if (one && one->windowHandle() == window)
                    return true;
            }
            return false;
        }
        for (QObject *one = object; one; one = one->parent()) {
            if (one->isWidgetType()) {
                // Not to be seen is a menu, whose commands have shortcuts all the same.
                const QWidget *top = static_cast<QWidget *>(one)->window();
                return !top->isVisible() || m_windows.contains(top);
            }
        }
        return true;    // a shortcut of the program as a whole
    }

    QVector<QPointer<QWidget>> m_windows;
};

// Stays until the work has ended: closing it, or Escape, only asks the work to stop.
class WorkDialog : public QProgressDialog
{
public:
    using QProgressDialog::QProgressDialog;
    void reject() override { emit canceled(); }

protected:
    void closeEvent(QCloseEvent *event) override
    {
        event->ignore();
        emit canceled();
    }
};

} // namespace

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

    const NoInput noInput;
    WorkDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.setLabelText(QString(label).arg(0).arg(0));
    auto *cancel = new QPushButton(QObject::tr("Cancel"), &dialog);
    dialog.setCancelButton(cancel);
    dialog.setWindowModality(Qt::ApplicationModal);
    dialog.setAutoClose(false);
    dialog.setAutoReset(false);
    // Moved itself: QProgressDialog::setValue() lets other events through.
    auto *bar = new QProgressBar(&dialog);
    bar->setRange(0, 0);
    dialog.setBar(bar);
    // Its own answer to Cancel is to hide, while the work still goes on.
    QObject::disconnect(&dialog, SIGNAL(canceled()), &dialog, SLOT(cancel()));
    QTimer::singleShot(400, &dialog, &QWidget::show);   // quick jobs finish before it appears

    QThread *thread = QThread::create([&work, &progress] { work(progress); });
    QEventLoop loop;
    QObject::connect(thread, &QThread::finished, &loop, &QEventLoop::quit);

    QTimer poll;
    poll.setInterval(100);
    QObject::connect(&poll, &QTimer::timeout, &dialog, [&] {
        const int t = total->load();
        if (t > 0) {
            bar->setRange(0, t);
            bar->setValue(std::min(done->load(), t));
            if (!cancelled->load())
                dialog.setLabelText(QString(label).arg(done->load()).arg(t));
        }
    });
    QObject::connect(&dialog, &QProgressDialog::canceled, &dialog, [&] {
        cancelled->store(true);
        cancel->setEnabled(false);
        dialog.setLabelText(QObject::tr("Stopping..."));
    });

    thread->start();
    poll.start();
    if (thread->isRunning())
        loop.exec();
    thread->wait();
    delete thread;
    poll.stop();
}

} // namespace ProgressRunner
