#include "vlmfinder.h"

#include "draftprompts.h"
#include "predictionstore.h"

#include "../core/project.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUuid>

#include <algorithm>

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("VlmFinder", text);
}

QJsonObject text()
{
    return {{"type", "string"}};
}

// The class of the project that a model means, by what it calls it.
QString classFor(const QString &said, const QStringList &classes)
{
    const QString word = said.simplified();
    for (const QString &name : classes) {
        if (name.compare(word, Qt::CaseInsensitive) == 0)
            return name;
    }
    // "cars" for car, "a car".
    for (const QString &name : classes) {
        const QRegularExpression whole(QStringLiteral("\\b%1(e?s)?\\b").arg(QRegularExpression::escape(name)), QRegularExpression::CaseInsensitiveOption);
        if (word.contains(whole) && word.size() <= name.size() + 6)
            return name;
    }
    return QString();
}

double overlap(const QRectF &a, const QRectF &b)
{
    const QRectF both = a.intersected(b);
    if (both.width() <= 0.0 || both.height() <= 0.0)
        return 0.0;
    const double shared = both.width() * both.height();
    return shared / (a.width() * a.height() + b.width() * b.height() - shared);
}

// The objects that are whole in an answer that is not, because it was cut off or has a mistake somewhere.
QJsonArray wholeObjects(const QString &answer)
{
    static const QRegularExpression entry(QStringLiteral("\\{[^{}]*\\}"));
    QJsonArray found;
    for (auto it = entry.globalMatch(answer); it.hasNext();) {
        const QJsonObject one = QJsonDocument::fromJson(it.next().captured().toUtf8()).object();
        if (one.contains(QStringLiteral("box_2d")) || one.contains(QStringLiteral("bbox_2d")))
            found.append(one);
    }
    return found;
}

} // namespace

VlmFinder::Form VlmFinder::formOf(const QString &model)
{
    const QString name = model.toLower();
    if (name.contains(QLatin1String("gemini")) || name.contains(QLatin1String("gemma")))
        return Form::Google;
    static const QRegularExpression qwen(QStringLiteral("qwen-?3"));
    if (name.contains(qwen))
        return Form::Qwen;
    return Form::Asked;
}

QString VlmFinder::warningFor(const QString &model)
{
    return formOf(model) == Form::Asked && !model.isEmpty()
               ? tr("The makers of this model describe no form for boxes, so they are often beside the objects. Gemini, Gemma and Qwen3-VL were taught to give them. Try a few images first.")
               : QString();
}

ChatServer::Request VlmFinder::boxesRequest(const QImage &image, const QStringList &classes, const QString &about, Form form)
{
    ChatServer::Request request;
    request.images = {image};
    QStringList prompt;
    if (!about.trimmed().isEmpty())
        prompt << QStringLiteral("About these images: %1").arg(about.simplified());
    prompt << QStringLiteral("Detect every instance of these kinds of objects: %1.").arg(classes.join(QStringLiteral(", ")))
           << QStringLiteral("Use exactly these names as labels. One entry for each single object, also for small and partly hidden ones. Leave out what you are not sure of.")
           << (form == Form::Google ? QStringLiteral("\"box_2d\" is [ymin, xmin, ymax, xmax], normalized to 0-1000.")
                                    : QStringLiteral("\"bbox_2d\" is [x1, y1, x2, y2]: the left, top, right and bottom edge, normalized to 0-1000 of the image's width and height."))
           << QStringLiteral("Answer with JSON only. When there is none of them, the list is empty.");
    request.prompt = prompt.join(QLatin1Char('\n'));
    const QJsonObject numbers{{"type", "array"}, {"items", QJsonObject{{"type", "integer"}}}, {"minItems", 4}, {"maxItems", 4}};
    // Written in the order of their names: the label comes after the box in none of them.
    const QJsonObject one = DraftPrompts::objectSchema({{form == Form::Google ? "box_2d" : "bbox_2d", numbers}, {"label", text()}});
    request.schema = DraftPrompts::objectSchema({{"objects", QJsonObject{{"type", "array"}, {"items", one}}}});
    request.mostTokens = 4096;
    return request;
}

QVector<Prediction> VlmFinder::readBoxes(const QString &answer, const QSize &image, const QStringList &classes, const QString &modelId, QString *problem, bool *unread)
{
    QVector<Prediction> found;
    QJsonArray objects;
    QJsonObject object;
    bool whole = false;
    // Some answer with the bare list, as they were taught.
    const qsizetype list = answer.indexOf(QLatin1Char('[')), brace = answer.indexOf(QLatin1Char('{'));
    if (list >= 0 && (brace < 0 || list < brace)) {
        const QJsonDocument bare = QJsonDocument::fromJson(answer.mid(list, answer.lastIndexOf(QLatin1Char(']')) - list + 1).toUtf8());
        whole = bare.isArray();
        objects = bare.array();
    }
    if (!whole && DraftPrompts::readObject(answer, &object) && object.value(QStringLiteral("objects")).isArray()) {
        whole = true;
        objects = object.value(QStringLiteral("objects")).toArray();
    }
    if (!whole)
        objects = wholeObjects(answer);
    if (unread)
        *unread = !whole && objects.isEmpty();
    if (!whole && objects.isEmpty()) {
        *problem = tr("the model's answer was not in the form asked for");
        return found;
    }
    int strange = 0, unknown = 0;
    for (const QJsonValue &value : std::as_const(objects)) {
        const QJsonObject one = value.toObject();
        const bool google = one.contains(QStringLiteral("box_2d"));
        const QJsonArray n = one.value(google ? QStringLiteral("box_2d") : QStringLiteral("bbox_2d")).toArray();
        double left = n.at(google ? 1 : 0).toDouble(-1), top = n.at(google ? 0 : 1).toDouble(-1), right = n.at(google ? 3 : 2).toDouble(-1), bottom = n.at(google ? 2 : 3).toDouble(-1);
        if (n.size() != 4 || std::min({left, top, right, bottom}) < 0.0 || std::max({left, top, right, bottom}) > 1010.0 || right <= left || bottom <= top) {
            ++strange;
            continue;
        }
        const QString name = classFor(one.value(QStringLiteral("label")).toString(), classes);
        if (name.isEmpty()) {
            ++unknown;
            continue;
        }
        const QRectF box = QRectF(QPointF(left / 1000.0 * image.width(), top / 1000.0 * image.height()), QPointF(right / 1000.0 * image.width(), bottom / 1000.0 * image.height()))
                               .intersected(QRectF(QPointF(0, 0), QSizeF(image)));
        if (box.width() < 1.0 || box.height() < 1.0) {
            ++strange;
            continue;
        }
        // Models that lose the thread repeat the same object to the end.
        if (std::any_of(found.cbegin(), found.cend(), [&](const Prediction &other) { return other.modelClassName == name && overlap(other.box, box) > 0.9; }))
            continue;
        Prediction prediction;
        prediction.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        prediction.type = ShapeType::Rect;
        prediction.points = {box.topLeft(), box.bottomRight()};
        prediction.box = box;
        prediction.score = 1.0f;         // they do not say how sure they are
        prediction.modelClassName = name;
        prediction.modelClassIndex = int(classes.indexOf(name));
        prediction.modelId = modelId;
        found.append(prediction);
    }
    QStringList said;
    if (strange > 0)
        said << tr("%1 box(es) that cannot be").arg(strange);
    if (unknown > 0)
        said << tr("%1 object(s) of other kinds").arg(unknown);
    if (!whole)
        said << tr("the part of the answer that could not be read");
    *problem = said.isEmpty() ? QString() : tr("left out: %1").arg(said.join(QStringLiteral(", ")));
    return found;
}

ChatServer::Request VlmFinder::classesRequest(const QImage &image, const QStringList &classes, bool onlyOne, const QString &about)
{
    ChatServer::Request request;
    request.images = {image};
    QStringList prompt;
    if (!about.trimmed().isEmpty())
        prompt << QStringLiteral("About these images: %1").arg(about.simplified());
    prompt << (onlyOne ? QStringLiteral("Which one of these does the whole image show best: %1?") : QStringLiteral("Which of these are true of the whole image: %1? There may be several, or none.")).arg(classes.join(QStringLiteral(", ")))
           << QStringLiteral("Use exactly these names. When you are not sure, the list is empty. Answer with JSON only.");
    request.prompt = prompt.join(QLatin1Char('\n'));
    QJsonObject name = text();
    name["enum"] = QJsonArray::fromStringList(classes);
    request.schema = DraftPrompts::objectSchema({{"classes", QJsonObject{{"type", "array"}, {"items", name}, {"maxItems", onlyOne ? 1 : int(classes.size())}}}});
    request.mostTokens = 200;
    return request;
}

QStringList VlmFinder::readClasses(const QString &answer, const QStringList &classes, bool onlyOne, QString *problem, bool *unread)
{
    QJsonObject object;
    const bool readable = DraftPrompts::readObject(answer, &object) && object.contains(QStringLiteral("classes"));
    if (unread)
        *unread = !readable;
    if (!readable) {
        *problem = tr("the model's answer was not in the form asked for");
        return {};
    }
    QStringList names;
    for (const QJsonValue &one : object.value(QStringLiteral("classes")).toArray()) {
        const QString name = classFor(one.toString(), classes);
        if (!name.isEmpty() && !names.contains(name))
            names << name;
    }
    problem->clear();
    if (onlyOne && names.size() > 1) {
        *problem = tr("more than one class was named");
        return {};
    }
    return names;
}

// ---- many images -------------------------------------------------------------------------------

VlmFindRun::VlmFindRun(Project *project, PredictionStore *store, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_store(store)
    , m_server(new ChatServer(this))
{
}

VlmFindRun::~VlmFindRun()
{
    m_run = 0;
    for (const QPointer<ChatCall> &call : std::as_const(m_calls)) {
        if (call)
            call->cancel();
    }
}

bool VlmFindRun::start(const QList<int> &frames, const Setup &setup, QString *error)
{
    const auto refuse = [error](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    if (m_running)
        return refuse(tr("It is running already."));
    QString why;
    if (!ChatServer::mayAsk(setup.server, &why))
        return refuse(why);
    if (setup.server.model.isEmpty())
        return refuse(tr("Choose a model."));
    if (setup.classes.isEmpty())
        return refuse(tr("Write what to look for."));
    if (frames.isEmpty())
        return refuse(tr("There are no such images."));
    m_setup = setup;
    m_summary = Summary();
    m_classes.clear();
    m_queue = frames;
    m_total = int(frames.size());
    m_working = m_inARow = m_unreadInARow = 0;
    m_running = true;
    ++m_run;
    emit started(m_total);
    QMetaObject::invokeMethod(this, &VlmFindRun::next, Qt::QueuedConnection);
    return true;
}

void VlmFindRun::stop()
{
    if (!m_running)
        return;
    m_summary.stopped = true;
    m_queue.clear();
    end();
}

void VlmFindRun::end()
{
    m_running = false;
    ++m_run;
    const QList<QPointer<ChatCall>> calls = m_calls;
    m_calls.clear();
    for (const QPointer<ChatCall> &call : calls) {
        if (call)
            call->cancel();
    }
    emit finished();
}

void VlmFindRun::next()
{
    while (m_running && !m_queue.isEmpty() && m_working < m_setup.server.atOnce) {
        const int frame = m_queue.takeFirst();
        const QImage image = frame < m_project->frameCount() ? m_project->frameAt(frame) : QImage();
        const auto done = [this, frame, size = image.size(), run = m_run](const ChatServer::Answer &answer) {
            if (run != m_run)
                return;
            --m_working;
            m_calls.removeIf([](const QPointer<ChatCall> &call) { return call.isNull(); });
            QString problem = answer.error;
            bool unread = false;
            m_summary.tokensRead += answer.tokensRead;
            m_summary.tokensWritten += answer.tokensWritten;
            m_summary.cost += std::max(0.0, answer.cost);
            if (answer.ok() && m_setup.boxes) {
                const QVector<Prediction> found = VlmFinder::readBoxes(answer.text, size, m_setup.classes, m_setup.server.model, &problem, &unread);
                if (answer.cutOff && !unread)
                    problem = tr("there are more objects than the model had room for");
                // Nothing was learned about the image, so what waits there stays.
                if (!unread)
                    m_store->setFramePredictions(frame, found);
                m_summary.found += int(found.size());
            } else if (answer.ok()) {
                const QStringList names = VlmFinder::readClasses(answer.text, m_setup.classes, m_setup.onlyOne, &problem, &unread);
                if (!unread)
                    m_classes.insert(frame, names);
                m_summary.found += names.isEmpty() ? 0 : 1;
            }
            m_inARow = answer.ok() ? 0 : m_inARow + 1;
            m_unreadInARow = unread ? m_unreadInARow + 1 : answer.ok() ? 0 : m_unreadInARow;
            if (!answer.ok() || unread)
                ++m_summary.failed;
            if (!problem.isEmpty() && m_summary.problems.size() < 50)
                m_summary.problems << QStringLiteral("%1: %2").arg(m_project->frameLabel(frame), problem);
            ++m_summary.images;
            emit progress(m_summary.images, m_total);
            // A server that is gone, or a key without credit: the rest would fail as well.
            if (m_inARow >= 3 || (m_inARow > 0 && m_summary.images == m_inARow && m_total > 1 && m_inARow >= 2)) {
                m_summary.error = answer.error;
                m_queue.clear();
                end();
                return;
            }
            // Nor does a model that does not understand what is wanted learn it on the way, and it may cost money.
            if (m_unreadInARow >= 5 && !m_queue.isEmpty()) {
                m_summary.error = tr("%1 answers in a row could not be read. Choose another model.").arg(m_unreadInARow);
                m_queue.clear();
                end();
                return;
            }
            if (m_queue.isEmpty() && m_working == 0)
                end();
            else
                QMetaObject::invokeMethod(this, &VlmFindRun::next, Qt::QueuedConnection);
        };
        ++m_working;
        if (image.isNull()) {
            ChatServer::Answer unread;
            unread.error = tr("the image could not be read");
            done(unread);
            continue;
        }
        const ChatServer::Request request = m_setup.boxes ? VlmFinder::boxesRequest(image, m_setup.classes, m_setup.about, VlmFinder::formOf(m_setup.server.model))
                                                          : VlmFinder::classesRequest(image, m_setup.classes, m_setup.onlyOne, m_setup.about);
        m_calls.append(m_server->ask(m_setup.server, request, done));
    }
}
