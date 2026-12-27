#include "textexport.h"

#include "exportloop.h"
#include "../ai/textquestions.h"
#include "../core/fileio.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace {

QString tr(const char *text) { return QCoreApplication::translate("TextExport", text); }

QByteArray cell(const QString &text)
{
    QByteArray bytes = text.toUtf8();
    return '"' + bytes.replace("\"", "\"\"") + '"';
}

} // namespace

QVector<TextExport::FormatInfo> TextExport::formats()
{
    return {{Format::Chat, QStringLiteral("chat"), tr("Chat lines (JSONL)"), tr("For Gemma, Qwen, Llama and others with TRL, Unsloth, Axolotl or LLaMA-Factory. train.jsonl, val.jsonl and dataset_info.json.")},
            {Format::Alpaca, QStringLiteral("alpaca"), tr("Alpaca (JSON)"), tr("instruction, input and output, as many older scripts read them.")},
            {Format::Table, QStringLiteral("table"), tr("Table (CSV)"), tr("To look through in Excel or LibreOffice.")}};
}

QString TextExport::passageFor(const QString &text, const TextPair &pair, int most)
{
    const QStringList parts = TextQuestions::passages(text, most);
    if (parts.size() < 2)
        return parts.value(0);
    static const QRegularExpression word(QStringLiteral("[\\p{L}\\p{M}\\p{N}]{3,}"), QRegularExpression::UseUnicodePropertiesOption);
    const auto wordsOf = [](const QString &one) {
        QSet<QString> words;
        for (auto it = word.globalMatch(one.toLower()); it.hasNext();)
            words.insert(it.next().captured());
        return words;
    };
    const QSet<QString> wanted = wordsOf(pair.question + QLatin1Char(' ') + pair.answer);
    int best = 0;
    qsizetype shared = -1;
    for (int i = 0; i < parts.size(); ++i) {
        const qsizetype here = (wordsOf(parts.at(i)) & wanted).size();
        if (here > shared) {
            shared = here;
            best = i;
        }
    }
    return parts.at(best);
}

IoReport TextExport::save(const TextProject &project, Format format, const Options &options)
{
    IoReport report;
    QVector<int> texts;
    int drafts = 0;
    for (int i = 0; i < project.count(); ++i) {
        bool any = false;
        for (const TextPair &pair : project.file(i).pairs) {
            const bool usable = pair.isComplete() && (options.drafts || !pair.origin.isDraft());
            drafts += pair.isComplete() && !usable;
            any = any || usable;
        }
        if (any)
            texts.append(i);
    }
    if (texts.isEmpty()) {
        report.fail(drafts > 0 ? tr("None of the %1 questions has been checked yet. Accept or correct them first.").arg(drafts) : tr("There are no questions with answers yet."));
        return report;
    }
    if (!FileIO::makePath(options.folder)) {
        report.fail(tr("The folder %1 could not be made.").arg(QDir::toNativeSeparators(options.folder)));
        return report;
    }
    // Which texts are held out goes by their names, so that it stays the same with more texts:
    // never the questions about one text on both sides.
    QVector<int> order = texts;
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        const auto key = [&](int i) { return QCryptographicHash::hash(project.file(i).name.toUtf8(), QCryptographicHash::Md5); };
        return key(a) < key(b);
    });
    const int held = format == Format::Table || texts.size() < 2 ? 0 : std::clamp(int(options.validation * double(texts.size()) + 0.5), options.validation > 0.0 ? 1 : 0, int(texts.size()) - 1);
    const QSet<int> validation(order.cbegin(), order.cbegin() + held);

    QByteArray lines[2];
    QJsonArray lists[2];
    QByteArray table = "\xef\xbb\xbftext,question,answer,language,checked\n";
    int missing = 0;
    for (int k = 0; k < texts.size(); ++k) {
        if (options.progress && !options.progress(k, int(texts.size()))) {
            report.fail(QStringLiteral("Cancelled."));
            return report;
        }
        const TextFile &file = project.file(texts.at(k));
        const int part = validation.contains(texts.at(k)) ? 1 : 0;
        QString error;
        const QString text = options.withText ? project.textOf(texts.at(k), &error) : QString();
        if (!error.isEmpty()) {
            ++missing;
            continue;
        }
        ++report.frames;
        for (const TextPair &pair : file.pairs) {
            if (!pair.isComplete() || (pair.origin.isDraft() && !options.drafts))
                continue;
            ++report.shapes;
            const QString question = pair.question.trimmed(), answer = pair.answer.trimmed();
            const QString passage = options.withText ? passageFor(text, pair) : QString();
            if (format == Format::Chat) {
                const QString asked = passage.isEmpty() ? question : passage + QStringLiteral("\n\n") + question;
                const QJsonObject line{{"messages", QJsonArray{QJsonObject{{"role", "user"}, {"content", asked}}, QJsonObject{{"role", "assistant"}, {"content", answer}}}}};
                lines[part] += QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n';
            } else if (format == Format::Alpaca) {
                lists[part].append(QJsonObject{{"instruction", question}, {"input", passage}, {"output", answer}});
            } else {
                table += cell(file.name) + ',' + cell(question) + ',' + cell(answer) + ',' + pair.language.toUtf8() + ',' + (pair.origin.isDraft() ? "no" : "yes") + '\n';
            }
        }
    }
    const QDir folder(options.folder);
    const auto write = [&](const QString &name, const QByteArray &content) {
        if (!ExportLoop::writeFile(folder.filePath(name), content, &report))
            return false;
        report.outputs << name;
        return true;
    };
    if (format == Format::Table) {
        if (!write(QStringLiteral("questions.csv"), table))
            return report;
    } else {
        const char *const names[] = {"train", "val"};
        QJsonObject info;
        for (int part = 0; part < 2; ++part) {
            const QString name = QLatin1String(names[part]) + (format == Format::Chat ? QStringLiteral(".jsonl") : QStringLiteral(".json"));
            const QByteArray content = format == Format::Chat ? lines[part] : lists[part].isEmpty() ? QByteArray() : QJsonDocument(lists[part]).toJson();
            if (content.isEmpty()) {
                QFile::remove(folder.filePath(name));    // of an earlier export
                continue;
            }
            if (!write(name, content))
                return report;
            QJsonObject about{{"file_name", name}};
            if (format == Format::Chat) {
                about.insert("formatting", "sharegpt");
                about.insert("columns", QJsonObject{{"messages", "messages"}});
                about.insert("tags", QJsonObject{{"role_tag", "role"}, {"content_tag", "content"}, {"user_tag", "user"}, {"assistant_tag", "assistant"}});
            }
            info.insert(QStringLiteral("texts_") + QLatin1String(names[part]), about);
        }
        // What LLaMA-Factory looks for; the others do not mind it.
        if (!write(QStringLiteral("dataset_info.json"), QJsonDocument(info).toJson()))
            return report;
    }
    if (drafts > 0)
        report.warn(tr("%1 question(s) that nobody has checked were left out.").arg(drafts));
    if (missing > 0)
        report.warn(tr("%1 text(s) could not be read; their questions were left out.").arg(missing));
    if (held > 0)
        report.note(tr("%1 of %2 texts are held out for validation, with all of their questions.").arg(held).arg(texts.size()));
    report.summary = tr("%1 questions about %2 texts").arg(report.shapes).arg(report.frames);
    report.frames = report.shapes = 0;
    report.ok = true;
    return report;
}
