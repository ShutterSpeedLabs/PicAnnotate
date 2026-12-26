#include "patientframes.h"

#include "../core/framecache.h"
#include "../core/project.h"
#include "../remote/remotedisk.h"
#include "../remote/remotemodel.h"
#include "../remote/workplace.h"

#include <QTimer>

namespace {
constexpr int kStepMs = 700;   // as RemoteModel does
const QLatin1String kUnreadable("unreadable:");
}

PatientFrames::PatientFrames(Project *project, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_timer(new QTimer(this))
{
    m_timer->setSingleShot(true);
    m_timer->setInterval(kStepMs);
    connect(m_timer, &QTimer::timeout, this, [this] {
        m_waitedMs += kStepMs;
        // A copy: the run may end in it, which takes this one away.
        if (const auto again = m_again)
            again();
    });
}

void PatientFrames::begin(const std::function<void()> &again)
{
    end();
    m_again = again;
    m_problem.clear();
    m_waitedMs = 0;
    m_leftOut.clear();
}

void PatientFrames::end()
{
    m_timer->stop();
    m_again = nullptr;
}

std::optional<QImage> PatientFrames::read(int frame)
{
    const QString path = m_project->isVideoSource() ? QString() : m_project->framePath(frame);
    const bool elsewhere = RemoteDisk::isRemote(path);
    RemoteLink *link = elsewhere ? WorkPlace::linkTo(RemoteDisk::computerOf(path)) : nullptr;
    const auto isDown = [&] { return elsewhere && (!link || link->state() != RemoteLink::State::Ready); };

    // Without a line it is not even tried: what is read ahead waits for the line as well, and
    // the window would stand still behind it.
    if (!isDown() || m_project->frameCache().contains(frame)) {
        const QImage image = m_project->frameAt(frame);
        // The window waits for this one as well: it is on its way, over a slow line.
        const bool coming = image.isNull() && m_project->frameCache().isAwaited(frame);
        if (!coming && (!image.isNull() || !isDown())) {
            m_waitedMs = 0;
            if (image.isNull())
                leaveOut(frame);
            return image;
        }
    }

    if (!link) {
        m_problem = tr("The images are on a computer that is not in the list any more (AI > Computers).");
    } else if (m_waitedMs >= RemoteModel::s_patienceMs || (m_waitedMs > 0 && link->about().isEmpty() && link->state() == RemoteLink::State::Failed)) {
        // One that has never been there is not waited for.
        m_problem = tr("The connection to %1, where the images are, is gone. What was found until then is kept. "
                       "Start again when it is back.").arg(link->computer().name);
        if (const QString why = link->problem(); !why.isEmpty())
            m_problem += QStringLiteral("\n\n") + why;
    } else if (!m_timer->isActive()) {
        link->connectNow();
        m_timer->start();
    }
    return std::nullopt;
}

QString PatientFrames::unreadable(const QString &path)
{
    return kUnreadable + tr("%1 could not be read.").arg(path);
}

bool PatientFrames::isUnreadable(const QString &error)
{
    return error.startsWith(kUnreadable);
}

QString PatientFrames::said() const
{
    return m_leftOut.isEmpty() ? QString() : tr("%n image(s) could not be read and were left out.", nullptr, leftOut());
}
