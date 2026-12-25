#include "fileio.h"
#include "edithistory.h"

#include "annotationcontroller.h"
#include "project.h"

#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUndoStack>

#include <algorithm>

namespace {

constexpr quint32 kMagic = 0x50414849;            // "PAHI"
constexpr qint64 kLargest = 256ll * 1024 * 1024;  // of the file; the oldest changes go first

QByteArray packed(const QJsonObject &json)
{
    return qCompress(QJsonDocument(json).toJson(QJsonDocument::Compact), 6);
}

// Calls `take` for every record until it returns false.
void readRecords(const QString &path, const std::function<bool(const QJsonObject &)> &take)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return;
    QDataStream in(&file);
    in.setVersion(QDataStream::Qt_6_0);
    quint32 magic = 0;
    in >> magic;
    if (magic != kMagic)
        return;
    while (!in.atEnd()) {
        QByteArray record;
        in >> record;
        if (in.status() != QDataStream::Ok)
            return;   // the computer went off while it was written: the rest is lost, not all
        if (!take(QJsonDocument::fromJson(qUncompress(record)).object()))
            return;
    }
}

const char *const kWho[] = {"hand", "model", "agent"};

} // namespace

EditHistory::EditHistory(Project *project, AnnotationController *annotations, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_annotations(annotations)
{
    // After a command, all that belong to it have been told.
    connect(annotations->undoStack(), &QUndoStack::indexChanged, this, [this] { note(); });
}

QString EditHistory::fileFor(const QString &projectFile)
{
    const QFileInfo info(projectFile);
    return info.absolutePath() + QLatin1Char('/') + info.completeBaseName() + QStringLiteral(".versions/history");
}

QString EditHistory::nameOf(int frame) const
{
    return m_project->isVideoSource() ? QStringLiteral("#%1").arg(frame) : m_project->frameLabel(frame);
}

void EditHistory::openProject(const QString &projectFile)
{
    m_projectFile = projectFile;
    m_new.clear();
    m_last = std::as_const(*m_project).storedFrames();
    m_index = m_annotations->undoStack()->index();
}

void EditHistory::note()
{
    QUndoStack *stack = m_annotations->undoStack();
    const int index = stack->index();
    const bool undone = index < m_index;
    // Without steps it is what cannot be undone, such as an import.
    const QString text = stack->count() == 0 ? tr("Import") : undone ? tr("Undo: %1").arg(stack->text(index)) : index > 0 ? stack->text(index - 1) : QString();
    m_index = index;
    // Which images a step changed is not always told, above all for one over the whole
    // project. They are found quickly: what did not change still shares its data.
    const QMap<int, FrameAnnotations> &now = std::as_const(*m_project).storedFrames();
    QList<int> frames;
    auto was = m_last.constBegin();
    for (auto it = now.constBegin(); it != now.constEnd(); ++it) {
        for (; was != m_last.constEnd() && was.key() < it.key(); ++was)
            frames.append(was.key());
        if (was == m_last.constEnd() || was.key() != it.key()) {
            frames.append(it.key());
            continue;
        }
        if (was->shapes().constData() != it->shapes().constData() || was->texts().constData() != it->texts().constData() || was->imageClasses() != it->imageClasses()
            || was->tags() != it->tags() || was->links() != it->links() || was->fields() != it->fields() || was->boxesComplete() != it->boxesComplete()
            || was->isLeftOut() != it->isLeftOut() || was->leftOutWhy() != it->leftOutWhy())
            frames.append(it.key());
        ++was;
    }
    for (; was != m_last.constEnd(); ++was)
        frames.append(was.key());
    for (int frame : std::as_const(frames)) {
        Stored one;
        one.entry.before = m_last.value(frame);
        one.entry.after = now.value(frame);
        if (now.contains(frame))
            m_last.insert(frame, one.entry.after);
        else
            m_last.remove(frame);
        const Difference what = difference(one.entry.before, one.entry.after);
        if (what.isEmpty())
            continue;
        one.image = nameOf(frame);
        one.entry.when = QDateTime::currentDateTime();
        one.entry.what = text;
        const bool byModel = !what.come.isEmpty() && std::all_of(what.come.cbegin(), what.come.cend(), [](const AnnoShape &shape) { return shape.source() == ShapeSource::Predicted; });
        one.entry.who = m_agent ? Who::Agent : byModel && !undone ? Who::Model : Who::Hand;
        m_new.append(one);
        emit changed(frame);
    }
}

QVector<EditHistory::Entry> EditHistory::of(int frame) const
{
    const QString image = nameOf(frame);
    QVector<Entry> list;
    if (!m_projectFile.isEmpty()) {
        FrameAnnotations last;
        readRecords(fileFor(m_projectFile), [&](const QJsonObject &json) {
            if (json["image"].toString() != image)
                return true;
            Entry one;
            one.when = QDateTime::fromMSecsSinceEpoch(json["when"].toInteger());
            one.what = json["what"].toString();
            one.who = json["who"].toString() == QLatin1String(kWho[2]) ? Who::Agent : json["who"].toString() == QLatin1String(kWho[1]) ? Who::Model : Who::Hand;
            // Mostly what the one before ended with, and then it is not written twice.
            one.before = json.contains("before") ? FrameAnnotations::fromJson(json["before"].toObject()) : last;
            one.after = FrameAnnotations::fromJson(json["after"].toObject());
            last = one.after;
            list.append(one);
            return true;
        });
    }
    for (const Stored &one : m_new) {
        if (one.image == image)
            list.append(one.entry);
    }
    std::reverse(list.begin(), list.end());
    if (list.size() > kMostPerImage)
        list.resize(kMostPerImage);
    return list;
}

bool EditHistory::projectSaved(const QString &projectFile, QString *error)
{
    const QString path = fileFor(projectFile);
    const bool elsewhere = !m_projectFile.isEmpty() && fileFor(m_projectFile) != path;
    if (m_new.isEmpty() && !elsewhere) {
        m_projectFile = projectFile;
        return true;
    }
    const auto fail = [error](const QFile &file) {
        if (error)
            *error = QObject::tr("The history could not be written to %1: %2").arg(QDir::toNativeSeparators(file.fileName()), file.errorString());
        return false;
    };
    FileIO::makePath(QFileInfo(path).absolutePath());
    if (elsewhere && QFile::exists(fileFor(m_projectFile)) && !QFile::exists(path))
        FileIO::copyFile(fileFor(m_projectFile), path);   // saved under another name: its past goes along
    QFile file(path);
    if (file.size() > kLargest) {
        // The older half is given up.
        QVector<QByteArray> kept;
        qint64 bytes = 0;
        readRecords(path, [&](const QJsonObject &json) {
            kept.append(packed(json));
            bytes += kept.last().size();
            return true;
        });
        while (!kept.isEmpty() && bytes > kLargest / 2)
            bytes -= kept.takeFirst().size();
        if (!file.open(QIODevice::WriteOnly))
            return fail(file);
        QDataStream out(&file);
        out.setVersion(QDataStream::Qt_6_0);
        out << kMagic;
        for (const QByteArray &record : std::as_const(kept))
            out << record;
        file.close();
    }
    const bool isNew = !file.exists() || file.size() == 0;
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append))
        return fail(file);
    QDataStream out(&file);
    out.setVersion(QDataStream::Qt_6_0);
    if (isNew)
        out << kMagic;
    QHash<QString, QByteArray> written;   // how the last record of an image ended
    for (const Stored &one : std::as_const(m_new)) {
        const QJsonObject before = one.entry.before.toJson(), after = one.entry.after.toJson();
        QJsonObject json{{"when", one.entry.when.toMSecsSinceEpoch()}, {"who", kWho[int(one.entry.who)]}, {"what", one.entry.what}, {"image", one.image}, {"after", after}};
        const QByteArray start = QJsonDocument(before).toJson(QJsonDocument::Compact);
        if (written.value(one.image) != start)
            json["before"] = before;
        written[one.image] = QJsonDocument(after).toJson(QJsonDocument::Compact);
        out << packed(json);
    }
    if (out.status() != QDataStream::Ok || !file.flush())
        return fail(file);
    m_new.clear();
    m_projectFile = projectFile;
    return true;
}

EditHistory::Difference EditHistory::difference(const FrameAnnotations &before, const FrameAnnotations &after)
{
    Difference out;
    QHash<QString, const AnnoShape *> was;
    for (const AnnoShape &shape : before.shapes())
        was.insert(shape.id(), &shape);
    for (const AnnoShape &shape : after.shapes()) {
        const AnnoShape *old = was.take(shape.id());
        if (!old) {
            out.come.append(shape);
        } else if (old->toJson() != shape.toJson()) {
            out.changed.append(shape);
            out.changedFrom.append(*old);
        }
    }
    for (const AnnoShape &shape : before.shapes()) {
        if (was.contains(shape.id()))
            out.gone.append(shape);
    }
    QJsonObject a = before.toJson(), b = after.toJson();
    for (QJsonObject *json : {&a, &b}) {
        json->remove(QStringLiteral("shapes"));
        for (const char *key : {"width", "height", "imageWidth", "imageHeight", "status"})
            json->remove(QLatin1String(key));   // of its own accord
    }
    out.others = a != b;
    return out;
}

QString EditHistory::Difference::summary() const
{
    QStringList parts;
    if (!come.isEmpty())
        parts << QObject::tr("%n added", nullptr, int(come.size()));
    if (!gone.isEmpty())
        parts << QObject::tr("%n deleted", nullptr, int(gone.size()));
    if (!changed.isEmpty())
        parts << QObject::tr("%n changed", nullptr, int(changed.size()));
    if (others)
        parts << QObject::tr("texts, classes or marks");
    return parts.join(QStringLiteral(", "));
}
