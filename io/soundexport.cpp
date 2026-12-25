#include "soundexport.h"

#include "exportloop.h"
#include "steadychance.h"
#include "soundsamples.h"
#include "../core/fileio.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <random>

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("SoundExport", text);
}

QString plain(QString text)
{
    return text.replace(QLatin1Char('\t'), QLatin1Char(' ')).simplified();
}

QString nameOf(const SoundProject &project, const SoundMark &mark)
{
    const LabelClass *label = project.classes().findClass(mark.labelId);
    return label ? label->name : QString();
}

// "Hall A/talk 1.mp3" as a name for a file of its own.
QString flat(const QString &name)
{
    QString stem = QFileInfo(name).path() == QLatin1String(".") ? QFileInfo(name).completeBaseName() : QFileInfo(name).path() + QLatin1Char('_') + QFileInfo(name).completeBaseName();
    return stem.replace(QLatin1Char('/'), QLatin1Char('_'));
}

SoundSamples samplesOf(const QString &path, QString *error)
{
    SoundLoader loader;
    SoundSamples got;
    QEventLoop loop;
    bool there = false;
    QObject::connect(&loader, &SoundLoader::loaded, &loop, [&](const SoundSamples &samples, const QString &why) {
        got = samples;
        *error = why;
        there = true;
        loop.quit();
    });
    loader.load(path);
    if (!there)
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    return got;
}

} // namespace

QString SoundExport::clock(double time, QChar point)
{
    const qint64 ms = std::llround(std::max(0.0, time) * 1000.0);
    return QStringLiteral("%1:%2:%3%4%5").arg(ms / 3600000, 2, 10, QLatin1Char('0')).arg(ms / 60000 % 60, 2, 10, QLatin1Char('0')).arg(ms / 1000 % 60, 2, 10, QLatin1Char('0')).arg(point).arg(ms % 1000, 3, 10, QLatin1Char('0'));
}

double SoundExport::seconds(const QString &text, bool *ok)
{
    double sum = 0.0;
    *ok = !text.trimmed().isEmpty();
    for (const QString &part : text.trimmed().split(QLatin1Char(':'))) {
        bool number = false;
        sum = sum * 60.0 + QString(part).replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&number);
        *ok = *ok && number;
    }
    return sum;
}

QVector<SoundExport::FormatInfo> SoundExport::formats()
{
    return {{Format::JsonLines, "jsonl", tr("JSON lines"), tr("One line for each mark, with everything that is known about it.")},
            {Format::CvatTsv, "cvat", tr("CVAT (Generic TSV 1.0)"), tr("A table that CVAT takes in for audio tasks, with a column for each field.")},
            {Format::Audacity, "audacity", tr("Audacity label tracks"), tr("A text file for each recording: File > Import > Labels in Audacity.")},
            {Format::Srt, "srt", tr("Subtitles (SRT)"), tr("What is said, for each recording or video.")},
            {Format::Rttm, "rttm", tr("Who speaks when (RTTM)"), tr("As programs that measure speaker recognition read it.")},
            {Format::SpeechLists, "speech", tr("Speech recognition"), tr("Every stretch with a text as a WAV file of its own, with lists for training Whisper and others: metadata.csv for Hugging Face, and a manifest for NeMo.")}};
}

IoReport SoundExport::save(const SoundProject &project, Format format, const Options &options)
{
    IoReport report;
    const QDir root(options.folder);
    if (!FileIO::makePath(options.folder)) {
        report.fail(tr("Could not make the folder %1.").arg(QDir::toNativeSeparators(options.folder)));
        return report;
    }
    QVector<int> files;
    for (int i = 0; i < project.count(); ++i) {
        if (project.file(i).isLabelled() && (!options.onlyDone || project.file(i).done))
            files.append(i);
    }
    if (files.isEmpty()) {
        report.fail(options.onlyDone ? tr("No recording is marked as done.") : tr("Nothing is labelled yet."));
        return report;
    }
    int drafts = 0;
    const auto textOf = [&](const SoundMark &mark) {
        if (mark.text.isEmpty())
            return QString();
        if (mark.origin.isDraft() && !options.drafts) {
            ++drafts;
            return QString();
        }
        return mark.text;
    };
    // Two recordings of the same name in other folders.
    QHash<QString, int> used;
    const auto ownName = [&used](const QString &name) {
        const int n = used[name]++;
        return n == 0 ? name : QStringLiteral("%1_%2").arg(name).arg(n + 1);
    };
    QByteArray out;
    switch (format) {
    case Format::JsonLines:
        for (int i : std::as_const(files)) {
            const SoundFile &file = project.file(i);
            for (const SoundMark &mark : file.marks) {
                QJsonObject row = mark.toJson(project.classes());
                row["file"] = file.name;
                row.remove("lane");
                row["lane"] = project.lanes().value(mark.lane);
                const QString text = textOf(mark);
                if (text.isEmpty())
                    row.remove("text");
                if (!file.classes.isEmpty())
                    row["classes_of_recording"] = QJsonArray::fromStringList(file.classes);
                out += QJsonDocument(row).toJson(QJsonDocument::Compact) + '\n';
                ++report.shapes;
            }
            if (file.marks.isEmpty())
                out += QJsonDocument(QJsonObject{{"file", file.name}, {"classes_of_recording", QJsonArray::fromStringList(file.classes)}}).toJson(QJsonDocument::Compact) + '\n';
            ++report.frames;
        }
        report.ok = ExportLoop::writeFile(root.filePath("sound.jsonl"), out, &report);
        break;
    case Format::CvatTsv: {
        QStringList fields;
        for (const LabelClass &label : project.classes().classes()) {
            for (const ClassField &field : label.fields) {
                if (!fields.contains(field.name))
                    fields << field.name;
            }
        }
        out = "id\tfilename\tsubset\tstart\tstop\tlabel\tsource\tscore\ttranscript\tspeaker";
        for (const QString &name : std::as_const(fields))
            out += '\t' + plain(name).toUtf8();
        out += '\n';
        int id = 0;
        for (int i : std::as_const(files)) {
            const SoundFile &file = project.file(i);
            for (const SoundMark &mark : file.marks) {
                const QString label = nameOf(project, mark);
                out += QByteArray::number(++id) + '\t' + plain(file.name).toUtf8() + "\tdefault\t" + clock(mark.from).toUtf8() + '\t' + clock(mark.to).toUtf8() + '\t'
                       + plain(label.isEmpty() ? project.lanes().value(mark.lane) : label).toUtf8() + '\t' + (mark.score >= 0.0 ? "auto" : "manual") + '\t' + (mark.score >= 0.0 ? QByteArray::number(mark.score, 'f', 3) : QByteArray("1"))
                       + '\t' + plain(textOf(mark)).toUtf8() + '\t' + plain(mark.speaker).toUtf8();
                for (const QString &name : std::as_const(fields))
                    out += '\t' + plain(mark.fields.value(name).toString()).toUtf8();
                out += '\n';
                ++report.shapes;
            }
            ++report.frames;
        }
        report.ok = ExportLoop::writeFile(root.filePath("annotations.tsv"), out, &report);
        break;
    }
    case Format::Audacity:
    case Format::Srt:
        for (int i : std::as_const(files)) {
            const SoundFile &file = project.file(i);
            QByteArray text;
            int number = 0;
            for (const SoundMark &mark : file.marks) {
                const QString said = textOf(mark);
                if (format == Format::Audacity) {
                    QStringList parts{nameOf(project, mark), mark.speaker, said};
                    parts.removeAll(QString());
                    text += QByteArray::number(mark.from, 'f', 6) + '\t' + QByteArray::number(mark.to, 'f', 6) + '\t' + plain(parts.join(QStringLiteral(": "))).toUtf8() + '\n';
                } else if (!said.isEmpty()) {
                    text += QByteArray::number(++number) + '\n' + clock(mark.from, ',').toUtf8() + " --> " + clock(mark.to, ',').toUtf8() + '\n'
                            + (mark.speaker.isEmpty() ? QString() : mark.speaker + QStringLiteral(": ")).toUtf8() + said.trimmed().toUtf8() + "\n\n";
                } else {
                    continue;
                }
                ++report.shapes;
            }
            if (text.isEmpty())
                continue;
            if (!ExportLoop::writeFile(root.filePath(ownName(flat(file.name)) + (format == Format::Srt ? ".srt" : ".txt")), text, &report))
                return report;
            ++report.frames;
        }
        report.ok = report.frames > 0;
        if (!report.ok)
            report.fail(tr("No mark has a text."));
        break;
    case Format::Rttm:
        for (int i : std::as_const(files)) {
            const SoundFile &file = project.file(i);
            bool any = false;
            for (const SoundMark &mark : file.marks) {
                if (mark.speaker.isEmpty())
                    continue;
                out += "SPEAKER " + flat(file.name).replace(' ', '_').toUtf8() + " 1 " + QByteArray::number(mark.from, 'f', 3) + ' ' + QByteArray::number(mark.seconds(), 'f', 3) + " <NA> <NA> "
                       + QString(mark.speaker).replace(' ', '_').toUtf8() + " <NA> <NA>\n";
                ++report.shapes;
                any = true;
            }
            report.frames += any ? 1 : 0;
        }
        if (out.isEmpty()) {
            report.fail(tr("No mark has a speaker."));
            return report;
        }
        report.ok = ExportLoop::writeFile(root.filePath("speakers.rttm"), out, &report);
        break;
    case Format::SpeechLists: {
        // Whole recordings are held out, never parts of one that also trains.
        QVector<int> order = files;
        std::mt19937 random(7);
        SteadyChance::shuffle(&order, random);
        const int held = files.size() < 3 ? 0 : std::max(1, int(std::lround(files.size() * options.validation)));
        const QSet<int> valid(order.cbegin(), order.cbegin() + held);
        QByteArray tables[2] = {"file_name,transcription\n", "file_name,transcription\n"}, manifests[2];
        int at = 0;
        for (int i : std::as_const(files)) {
            if (options.progress && !options.progress(at++, int(files.size()))) {
                report.fail(QStringLiteral("Cancelled."));
                return report;
            }
            const SoundFile &file = project.file(i);
            if (std::none_of(file.marks.cbegin(), file.marks.cend(), [&](const SoundMark &mark) { return !textOf(mark).isEmpty() && mark.seconds() > 0.05; }))
                continue;
            QString error;
            const SoundSamples samples = samplesOf(project.pathOf(i), &error);
            if (!error.isEmpty()) {
                const QString name = QFileInfo(file.name).fileName();
                report.warn(error.contains(name) ? error : name + QStringLiteral(": ") + error);
                continue;
            }
            const int part = valid.contains(i) ? 1 : 0;
            const QString folder = part ? QStringLiteral("validation") : QStringLiteral("train"), stem = ownName(flat(file.name));
            int number = 0;
            for (const SoundMark &mark : file.marks) {
                const QString text = plain(textOf(mark));
                if (text.isEmpty() || mark.seconds() <= 0.05)
                    continue;
                const QString name = QStringLiteral("%1_%2.wav").arg(stem).arg(++number, 4, 10, QLatin1Char('0'));
                if (!ExportLoop::writeFile(root.filePath(folder + QLatin1Char('/') + name), samples.wav(mark.from, mark.to), &report))
                    return report;
                QString quoted = text;
                tables[part] += name.toUtf8() + ",\"" + quoted.replace('"', QStringLiteral("\"\"")).toUtf8() + "\"\n";
                manifests[part] += QJsonDocument(QJsonObject{{"audio_filepath", folder + QLatin1Char('/') + name}, {"duration", std::round(mark.seconds() * 1000.0) / 1000.0}, {"text", text}, {"speaker", mark.speaker}, {"lang", mark.language}})
                                       .toJson(QJsonDocument::Compact) + '\n';
                ++report.shapes;
            }
            ++report.frames;
        }
        if (report.shapes == 0) {
            report.fail(tr("No mark has a text that was checked."));
            return report;
        }
        for (int part = 0; part < 2; ++part) {
            if (manifests[part].isEmpty())
                continue;
            const QString folder = part ? QStringLiteral("validation") : QStringLiteral("train");
            if (!ExportLoop::writeFile(root.filePath(folder + "/metadata.csv"), tables[part], &report) || !ExportLoop::writeFile(root.filePath(folder + "_manifest.jsonl"), manifests[part], &report))
                return report;
        }
        const QByteArray about = "# Speech with its text\n\nWritten by PicAnnotate. Every stretch is a WAV file of one channel at 16 kHz.\n\n"
                                 "- Hugging Face: `load_dataset(\"audiofolder\", data_dir=\".\")` reads `train/` and `validation/` with their\n  `metadata.csv`; the text is in `transcription`.\n"
                                 "- NeMo: `train_manifest.jsonl` and `validation_manifest.jsonl`.\n\nWhole recordings are held out for validation, never parts of one that is trained on.\n";
        report.ok = ExportLoop::writeFile(root.filePath("README.md"), about, &report);
        break;
    }
    }
    if (drafts > 0)
        report.note(tr("%1 text(s) that a model wrote and nobody has checked are left out.").arg(drafts));
    return report;
}

int SoundExport::read(SoundProject *project, const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = file.errorString();
        return -1;
    }
    const QString text = QString::fromUtf8(file.readAll()).remove(QChar(0xFEFF));
    const QStringList lines = text.split(QRegularExpression(QStringLiteral("\r?\n")));
    // Which recording is meant: by its whole name, its name without folders, or without
    // the ending either.
    QHash<QString, int> known;
    for (int i = project->count() - 1; i >= 0; --i) {
        const QString &name = project->file(i).name;
        for (const QString &key : {QFileInfo(name).completeBaseName(), flat(name), flat(name).replace(' ', '_'), QFileInfo(name).fileName(), name})
            known.insert(key.toLower(), i);
    }
    const auto find = [&](const QString &name) { return known.value(name.toLower(), known.value(QFileInfo(name).fileName().toLower(), known.value(QFileInfo(name).completeBaseName().toLower(), -1))); };
    QHash<int, SoundFile> changed;
    int count = 0, unknown = 0;
    const auto add = [&](int index, SoundMark mark) {
        if (index < 0) {
            ++unknown;
            return;
        }
        if (!changed.contains(index))
            changed.insert(index, project->file(index));
        mark.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        changed[index].marks.append(mark);
        ++count;
    };
    const QString suffix = QFileInfo(path).suffix().toLower();
    const int byName = find(QFileInfo(path).fileName());
    bool ok = false, ok2 = false;
    if (suffix == QLatin1String("tsv")) {
        const QStringList heads = lines.value(0).split(QLatin1Char('\t'));
        const auto column = [&heads](const char *name) { return int(heads.indexOf(QRegularExpression(QStringLiteral("^\\s*%1\\s*$").arg(QLatin1String(name)), QRegularExpression::CaseInsensitiveOption))); };
        const int name = column("filename"), start = column("start"), stop = column("stop"), label = column("label"), transcript = column("transcript"), speaker = column("speaker"), score = column("score");
        if (start < 0 || stop < 0 || label < 0) {
            *error = tr("The table needs the columns filename, start, stop and label.");
            return -1;
        }
        static const QSet<QString> own{"id", "filename", "subset", "start", "stop", "label", "source", "score", "transcript", "speaker"};
        for (const QString &line : lines.mid(1)) {
            if (line.trimmed().isEmpty())
                continue;
            const QStringList cells = line.split(QLatin1Char('\t'));
            SoundMark mark;
            mark.from = seconds(cells.value(start), &ok);
            mark.to = seconds(cells.value(stop), &ok2);
            if (!ok || !ok2 || mark.to < mark.from)
                continue;
            if (const QString said = cells.value(label).trimmed(); !said.isEmpty())
                mark.labelId = project->classes().ensureClass(said);
            mark.text = cells.value(transcript).trimmed();
            mark.speaker = cells.value(speaker).trimmed();
            mark.score = score >= 0 && cells.value(score).toDouble() < 1.0 ? cells.value(score).toDouble() : -1.0;
            mark.lane = mark.text.isEmpty() && mark.speaker.isEmpty() ? std::min(1, int(project->lanes().size()) - 1) : 0;
            for (int i = 0; i < heads.size(); ++i) {
                if (!own.contains(heads.at(i).trimmed().toLower()) && !cells.value(i).trimmed().isEmpty())
                    mark.fields.insert(heads.at(i).trimmed(), cells.value(i).trimmed());
            }
            add(name >= 0 ? find(cells.value(name).trimmed()) : byName, mark);
        }
    } else if (suffix == QLatin1String("rttm")) {
        for (const QString &line : lines) {
            const QStringList cells = line.simplified().split(QLatin1Char(' '));
            if (cells.value(0) != QLatin1String("SPEAKER") || cells.size() < 8)
                continue;
            SoundMark mark;
            mark.from = cells.at(3).toDouble();
            mark.to = mark.from + cells.at(4).toDouble();
            mark.speaker = cells.at(7);
            add(find(cells.at(1)), mark);
        }
    } else if (suffix == QLatin1String("srt") || suffix == QLatin1String("vtt")) {
        static const QRegularExpression times(QStringLiteral("([\\d:]+[.,]\\d+)\\s*-->\\s*([\\d:]+[.,]\\d+)"));
        for (int i = 0; i < lines.size(); ++i) {
            const QRegularExpressionMatch match = times.match(lines.at(i));
            if (!match.hasMatch())
                continue;
            SoundMark mark;
            mark.from = seconds(match.captured(1), &ok);
            mark.to = seconds(match.captured(2), &ok2);
            QStringList said;
            while (i + 1 < lines.size() && !lines.at(i + 1).trimmed().isEmpty())
                said << lines.at(++i).trimmed();
            mark.text = said.join(QLatin1Char(' '));
            if (ok && ok2)
                add(byName, mark);
        }
    } else {
        // Audacity: from, to, words.
        for (const QString &line : lines) {
            const QStringList cells = line.split(QLatin1Char('\t'));
            SoundMark mark;
            mark.from = cells.value(0).toDouble(&ok);
            mark.to = cells.value(1).toDouble(&ok2);
            if (!ok || !ok2 || cells.size() < 3)
                continue;
            // One word is a class, more are a text.
            const QString said = cells.at(2).trimmed();
            if (project->classes().findClassByName(said) || !said.contains(QLatin1Char(' '))) {
                mark.labelId = said.isEmpty() ? -1 : project->classes().ensureClass(said);
                mark.lane = std::min(1, int(project->lanes().size()) - 1);
            } else {
                mark.text = said;
            }
            add(byName, mark);
        }
    }
    for (auto it = changed.begin(); it != changed.end(); ++it) {
        it->sort();
        project->setFile(it.key(), it.value());
    }
    if (count == 0) {
        *error = unknown > 0 ? tr("The labels are for recordings that are not here.") : tr("There are no labels of a kind that is known in this file.");
        return -1;
    }
    return count;
}
