#include "textproject.h"

#include "naturalorder.h"

#include "../io/plaintree.h"
#include "../remote/remotedisk.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUuid>

#include <algorithm>

namespace {

constexpr int kFormat = 1;
constexpr qint64 kLargest = 20 << 20;    // of a text; more is a log file

QString tr(const char *text) { return QCoreApplication::translate("TextProject", text); }

} // namespace

TextPair TextPair::make(const QString &question, const QString &answer, const QString &language, const TextOrigin &origin)
{
    TextPair pair;
    pair.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    pair.question = question;
    pair.answer = answer;
    pair.language = language;
    pair.origin = origin;
    return pair;
}

bool TextPair::operator==(const TextPair &other) const
{
    return id == other.id && question == other.question && answer == other.answer && language == other.language && origin == other.origin;
}

QJsonObject TextPair::toJson() const
{
    QJsonObject json{{"id", id}, {"question", question}, {"answer", answer}, {"language", language}};
    origin.writeTo(&json);
    return json;
}

TextPair TextPair::fromJson(const QJsonObject &json)
{
    TextPair pair;
    pair.id = json["id"].toString(QUuid::createUuid().toString(QUuid::WithoutBraces));
    pair.question = json["question"].toString();
    pair.answer = json["answer"].toString();
    pair.language = json["language"].toString(QStringLiteral("en"));
    pair.origin = TextOrigin::readFrom(json);
    return pair;
}

int TextFile::drafts() const
{
    return int(std::count_if(pairs.cbegin(), pairs.cend(), [](const TextPair &one) { return one.origin.isDraft(); }));
}

QStringList TextProject::suffixes() { return {"txt", "md", "markdown", "rst", "text"}; }

bool TextProject::isTextProject(const QString &path)
{
    QFile file(path);
    if (!path.endsWith(QLatin1String(".json"), Qt::CaseInsensitive) || !file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray all = file.size() < 50000000 ? file.readAll() : file.read(4000);
    return all.contains("\"picannotate_texts\"");
}

QStringList TextProject::textsIn(const QString &folder)
{
    const QDir root(folder);
    QStringList names;
    static const QRegularExpression other(QStringLiteral("^(licen[cs]e.*|copying|requirements.*|cmakelists|classes|labels)$"), QRegularExpression::CaseInsensitiveOption);
    int looked = 0;
    QDirIterator it(folder, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QFileInfo info(path);
        if (!suffixes().contains(info.suffix().toLower()) || other.match(info.completeBaseName()).hasMatch() || info.size() == 0 || info.size() > kLargest)
            continue;
        // Numbers are labels, or measurements. A look into the first files is enough.
        if (info.suffix().toLower() == QLatin1String("txt") && looked < 40) {
            ++looked;
            QFile file(path);
            if (file.open(QIODevice::ReadOnly)) {
                const QString begin = PlainTree::textOf(file.read(3000));
                const auto letters = std::count_if(begin.cbegin(), begin.cend(), [](QChar c) { return c.isLetter() || c.isMark(); });
                if (letters * 3 < begin.size())
                    continue;
            }
        }
        names << root.relativeFilePath(path);
    }
    NaturalOrder::sort(&names);
    return names;
}

QString TextProject::besideName(const QString &folder)
{
    QDir above(folder);
    const QString name = above.dirName();
    return name.isEmpty() || !above.cdUp() ? QDir(folder).filePath(QStringLiteral("questions.json")) : above.absoluteFilePath(name + QStringLiteral(" questions.json"));
}

bool TextProject::openFolder(const QString &folder, QString *error)
{
    const QStringList names = textsIn(folder);
    if (names.isEmpty()) {
        *error = tr("There are no texts in %1. Files that end in .txt, .md or .rst are opened.").arg(RemoteDisk::shown(folder));
        return false;
    }
    const bool same = QDir::cleanPath(folder) == m_folder;
    QVector<TextFile> files;
    for (const QString &name : names) {
        const int known = same ? indexOf(name) : -1;
        TextFile one;
        if (known >= 0)
            one = m_files.at(known);
        one.name = name;
        files.append(one);
    }
    // What was written about a text that is gone stays in the project.
    if (same) {
        for (const TextFile &one : std::as_const(m_files)) {
            if (!names.contains(one.name) && (!one.pairs.isEmpty() || one.done))
                files.append(one);
        }
    }
    m_folder = QDir::cleanPath(folder);
    m_files = files;
    return true;
}

QString TextProject::pathOf(int index) const
{
    return index < 0 || index >= m_files.size() ? QString() : m_folder + QLatin1Char('/') + m_files.at(index).name;
}

QString TextProject::textOf(int index, QString *error) const
{
    QFile file(pathOf(index));
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = tr("Could not read %1: %2").arg(RemoteDisk::shown(pathOf(index)), file.errorString());
        return {};
    }
    return PlainTree::textOf(file.read(kLargest)).replace(QLatin1String("\r\n"), QLatin1String("\n"));
}

int TextProject::indexOf(const QString &name) const
{
    for (int i = 0; i < m_files.size(); ++i) {
        if (m_files.at(i).name == name)
            return i;
    }
    return -1;
}

int TextProject::pairCount() const
{
    int count = 0;
    for (const TextFile &file : m_files)
        count += int(file.pairs.size());
    return count;
}

int TextProject::draftCount() const
{
    int count = 0;
    for (const TextFile &file : m_files)
        count += file.drafts();
    return count;
}

bool TextProject::save(const QString &path, QString *error) const
{
    QJsonArray files;
    for (const TextFile &one : m_files) {
        QJsonObject json{{"name", one.name}};
        if (one.done)
            json["done"] = true;
        QJsonArray pairs;
        for (const TextPair &pair : one.pairs)
            pairs.append(pair.toJson());
        if (!pairs.isEmpty())
            json["pairs"] = pairs;
        files.append(json);
    }
    const bool together = RemoteDisk::computerOf(path) == RemoteDisk::computerOf(m_folder);
    const QJsonObject root{{"picannotate_texts", kFormat}, {"folder", m_folder}, {"folder_from_here", together ? QFileInfo(path).absoluteDir().relativeFilePath(m_folder) : QString()}, {"files", files}};
    SaveFile file(path);
    const QByteArray text = QJsonDocument(root).toJson();
    if (file.open(QIODevice::WriteOnly) && file.write(text) == text.size() && file.commit())
        return true;
    *error = tr("Could not write %1: %2").arg(RemoteDisk::shown(path), file.errorString());
    return false;
}

bool TextProject::load(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = tr("Could not read %1: %2").arg(RemoteDisk::shown(path), file.errorString());
        return false;
    }
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    if (!root.contains("picannotate_texts")) {
        *error = tr("%1 is no project of texts.").arg(QFileInfo(path).fileName());
        return false;
    }
    if (root["picannotate_texts"].toInt() > kFormat) {
        *error = tr("%1 was written by a newer version of the program.").arg(QFileInfo(path).fileName());
        return false;
    }
    TextProject read;
    // Beside the project first, for a folder that was moved with it.
    const QString from = root["folder_from_here"].toString();
    const QString beside = from.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(path).absoluteDir().filePath(from));
    read.m_folder = !beside.isEmpty() && QFileInfo::exists(beside) ? beside : root["folder"].toString();
    for (const QJsonValue &value : root["files"].toArray()) {
        TextFile one;
        one.name = value[QLatin1String("name")].toString();
        one.done = value[QLatin1String("done")].toBool();
        for (const QJsonValue &pair : value[QLatin1String("pairs")].toArray())
            one.pairs.append(TextPair::fromJson(pair.toObject()));
        // No name of a file that somebody sends leads out of the folder.
        if (RemoteDisk::isInside(one.name, true))
            read.m_files.append(one);
    }
    // Texts that came into the folder since.
    QString none;
    read.openFolder(read.m_folder, &none);
    *this = read;
    return true;
}
