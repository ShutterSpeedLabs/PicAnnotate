#include "classproposer.h"

#include "draftprompts.h"

#include "../core/project.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QTimer>

#include <algorithm>

ClassProposer::ClassProposer(Project *project, QObject *parent) : QObject(parent), m_project(project), m_server(new ChatServer(this)) {}

QList<int> ClassProposer::someFrames(const Project &project, int count)
{
    QList<int> usable;
    for (int frame = 0; frame < project.frameCount(); ++frame) {
        if (!project.annotationsAt(frame).isLeftOut())
            usable << frame;
    }
    if (usable.size() <= count)
        return usable;
    QList<int> some;
    for (int i = 0; i < count; ++i)
        some << usable.at(qsizetype((2 * qint64(i) + 1) * usable.size() / (2 * count)));    // the middle of each stretch
    return some;
}

ChatServer::Request ClassProposer::request(const QImage &image, const QString &about)
{
    ChatServer::Request request;
    request.images = {image};
    request.system = QStringLiteral("You help to plan the labels of an image dataset.");
    QString prompt = QStringLiteral("Which kinds of objects on this image could be marked with a box, to train an object detector?\n"
                                    "\"objects\": short common names in English, in lower case and in the singular (\"car\", \"traffic light\"). Only what is clearly there, at most 12. "
                                    "No parts of objects, no background such as sky, road, wall or ground, no colours.\n"
                                    "\"scene\": two to four single words for the image as a whole, such as day or night, indoor or outdoor, and the weather when it can be seen.");
    if (!about.trimmed().isEmpty())
        prompt += QStringLiteral("\nAbout these images: %1").arg(about.simplified());
    request.prompt = prompt;
    const QJsonObject list{{"type", "array"}, {"items", QJsonObject{{"type", "string"}}}, {"maxItems", 12}};
    request.schema = DraftPrompts::objectSchema({{"objects", list}, {"scene", list}});
    request.mostTokens = 400;
    return request;
}

QString ClassProposer::singular(const QString &given)
{
    QString name = given.simplified().toLower();
    static const QHash<QString, QString> unusual{{"people", "person"}, {"persons", "person"}, {"men", "man"}, {"women", "woman"}, {"children", "child"}, {"mice", "mouse"}, {"geese", "goose"}, {"leaves", "leaf"},
                                                 {"shelves", "shelf"}, {"knives", "knife"}, {"wolves", "wolf"}, {"feet", "foot"}, {"teeth", "tooth"}, {"buses", "bus"}, {"scissors", "scissors"}, {"glasses", "glasses"},
                                                 {"trousers", "trousers"}, {"pants", "pants"}, {"jeans", "jeans"}, {"stairs", "stairs"}, {"binoculars", "binoculars"}, {"gas", "gas"}, {"lens", "lens"}, {"canvas", "canvas"}, {"skis", "skis"}};
    const qsizetype space = name.lastIndexOf(QLatin1Char(' '));
    const QString before = name.left(space + 1);
    QString last = name.mid(space + 1);
    if (unusual.contains(last))
        return before + unusual.value(last);
    const auto ends = [&last](const char *with) { return last.endsWith(QLatin1String(with)); };
    if (last.size() > 4 && ends("ies"))
        last = last.chopped(3) + QLatin1Char('y');
    else if (last.size() > 4 && (ends("sses") || ends("shes") || ends("ches") || ends("xes") || ends("zes")))
        last.chop(2);
    else if (last.size() > 3 && ends("s") && !ends("ss") && !ends("us") && !ends("is"))
        last.chop(1);
    return before + last;
}

bool ClassProposer::read(const QString &answer, QStringList *objects, QStringList *scenes)
{
    QJsonObject object;
    if (!DraftPrompts::readObject(answer, &object) || !object["objects"].isArray())
        return false;
    const auto names = [&object](const char *key, bool single) {
        QStringList out;
        for (const QJsonValue &one : object[QLatin1String(key)].toArray()) {
            QString name = one.toString().simplified();
            while (!name.isEmpty() && !name.back().isLetterOrNumber() && !name.back().isMark())
                name.chop(1);
            name = single ? singular(name) : name.toLower();
            if (!name.isEmpty() && name.size() < 40 && !out.contains(name))
                out << name;
        }
        return out;
    };
    *objects = names("objects", true);
    *scenes = names("scene", false);
    return true;
}

QVector<ClassProposer::Class> ClassProposer::counted(const QVector<QStringList> &perImage)
{
    QHash<QString, int> count;
    QStringList order;
    for (const QStringList &names : perImage) {
        for (const QString &name : names) {
            if (++count[name] == 1)
                order << name;
        }
    }
    QVector<Class> all;
    for (const QString &name : std::as_const(order))
        all.append({name, count.value(name)});
    std::stable_sort(all.begin(), all.end(), [](const Class &a, const Class &b) { return a.images > b.images; });
    // What is on one image alone is worth a class only when there is little else.
    const auto frequent = std::count_if(all.cbegin(), all.cend(), [](const Class &one) { return one.images > 1; });
    if (frequent >= 3)
        all.resize(frequent);
    return all.mid(0, 40);
}

bool ClassProposer::start(const ChatServer::Settings &server, const QString &about, int images, QString *error)
{
    if (m_running) {
        *error = tr("The model is looking already.");
        return false;
    }
    if (server.model.isEmpty()) {
        *error = tr("Choose a model.");
        return false;
    }
    if (!ChatServer::mayAsk(server, error))
        return false;
    m_queue = someFrames(*m_project, images);
    if (m_queue.isEmpty()) {
        *error = tr("There are no images.");
        return false;
    }
    m_settings = server;
    m_about = about;
    m_objects.clear();
    m_scenes.clear();
    m_problems.clear();
    m_total = int(m_queue.size());
    m_done = m_working = m_failures = 0;
    m_running = true;
    ++m_run;
    QTimer::singleShot(0, this, [this, run = m_run] {
        if (run == m_run && m_running)
            next();
    });
    return true;
}

void ClassProposer::stop()
{
    if (!m_running)
        return;
    ++m_run;
    m_running = false;
    m_queue.clear();
}

void ClassProposer::end(const QString &error)
{
    ++m_run;
    m_running = false;
    m_queue.clear();
    Proposal proposal;
    proposal.objects = counted(m_objects);
    proposal.scenes = counted(m_scenes);
    proposal.images = int(m_objects.size());
    proposal.problems = m_problems;
    proposal.error = proposal.images == 0 ? (error.isEmpty() ? m_problems.value(0) : error) : QString();
    emit finished(proposal);
}

void ClassProposer::next()
{
    while (m_running && m_working < std::max(1, m_settings.atOnce) && !m_queue.isEmpty()) {
        const int frame = m_queue.takeFirst();
        const QImage image = m_project->frameAt(frame);
        ++m_working;
        const auto took = [this, frame, run = m_run](const ChatServer::Answer &answer) {
            if (run != m_run)
                return;
            --m_working;
            ++m_done;
            QStringList objects, scenes;
            if (!answer.ok()) {
                m_problems << tr("image %1: %2").arg(frame + 1).arg(answer.error);
                if (++m_failures >= 4 && m_objects.isEmpty()) {
                    end(answer.error);
                    return;
                }
            } else if (read(answer.text, &objects, &scenes)) {
                m_objects << objects;
                m_scenes << scenes;
            } else {
                m_problems << tr("image %1: the answer could not be read").arg(frame + 1);
            }
            emit progress(m_done, m_total);
            next();
        };
        if (image.isNull()) {
            QTimer::singleShot(0, this, [took] {
                ChatServer::Answer none;
                none.error = tr("it could not be read");
                took(none);
            });
            continue;
        }
        m_server->ask(m_settings, request(image, m_about), took);
    }
    if (m_running && m_working == 0 && m_queue.isEmpty())
        end(QString());
}
