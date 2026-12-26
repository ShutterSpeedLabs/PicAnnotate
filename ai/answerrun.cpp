#include "answerrun.h"

#include "../core/project.h"

#include <QUuid>

AnswerRun::AnswerRun(Project *project, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_server(new ChatServer(this))
{
}

AnswerRun::~AnswerRun()
{
    m_run = 0;
    if (m_call)
        m_call->cancel();
}

bool AnswerRun::start(const QList<int> &frames, const Setup &setup, QString *error)
{
    const auto refuse = [error](const QString &why) {
        *error = why;
        return false;
    };
    if (m_running)
        return refuse(tr("It is running already."));
    if (setup.models.size() < 2)
        return refuse(tr("Choose at least two models."));
    if (setup.prompts.isEmpty())
        return refuse(tr("Write at least one question."));
    if (frames.isEmpty())
        return refuse(tr("There are no such images."));
    for (const ChatServer::Settings &one : setup.models) {
        QString why;
        if (!ChatServer::mayAsk(one, &why))
            return refuse(why);
        if (one.model.isEmpty())
            return refuse(tr("Choose a model in both places."));
    }
    m_setup = setup;
    m_queue.clear();
    m_done.clear();
    m_error.clear();
    // By model, not by question: a server that holds one model at a time would otherwise
    // load them in turn for every image.
    for (int frame : frames) {
        for (const QString &prompt : setup.prompts) {
            Work work;
            work.frame = frame;
            work.comparison.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            work.comparison.image = m_project->frameLabel(frame);
            work.comparison.prompt = prompt;
            m_queue.append(work);
        }
    }
    m_total = int(m_queue.size() * setup.models.size());
    m_asked = m_failed = 0;
    m_running = true;
    ++m_run;
    emit progress(0, m_total);
    QMetaObject::invokeMethod(this, &AnswerRun::next, Qt::QueuedConnection);
    return true;
}

void AnswerRun::stop()
{
    if (m_running)
        end();
}

void AnswerRun::end()
{
    m_running = false;
    ++m_run;
    if (m_call)
        m_call->cancel();
    m_queue.clear();
    emit finished();
}

void AnswerRun::next()
{
    if (!m_running)
        return;
    if (m_queue.isEmpty()) {
        end();
        return;
    }
    Work work = m_queue.takeFirst();
    const ChatServer::Settings &server = m_setup.models.at(work.model);
    ChatServer::Request request;
    request.images = {m_project->frameAt(work.frame)};
    request.prompt = m_setup.about.isEmpty() ? work.comparison.prompt : QStringLiteral("About these images: %1\n\n%2").arg(m_setup.about, work.comparison.prompt);
    request.mostTokens = 800;
    m_call = m_server->ask(server, request, [this, work, run = m_run](const ChatServer::Answer &answer) mutable {
        if (run != m_run)
            return;
        ++m_asked;
        emit progress(m_asked, m_total);
        if (!answer.ok()) {
            // Without one answer the question is of no use.
            if (++m_failed >= 3) {   // in a row: the server is gone, and the rest would only wait for it
                m_error = answer.error;
                end();
                return;
            }
        } else {
            m_failed = 0;
            const QString model = m_setup.models.at(work.model).model;
            work.comparison.answers.append({answer.text, model});
            if (++work.model < m_setup.models.size())
                m_queue.append(work);
            else
                m_done.append(work.comparison);
        }
        QMetaObject::invokeMethod(this, &AnswerRun::next, Qt::QueuedConnection);
    });
}
