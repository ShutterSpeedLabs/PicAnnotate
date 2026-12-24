#include "screenexport.h"

#include "exportloop.h"
#include "frameexporter.h"
#include "splitplanner.h"

#include "../core/project.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>

#include <algorithm>

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("ScreenExport", text);
}

QByteArray cell(QString text)
{
    // A sheet program would take these for formulas.
    if (!text.isEmpty() && QStringLiteral("=+-@").contains(text.front()) && !text.contains(QRegularExpression(QStringLiteral("^-?[0-9.]+$"))))
        text.prepend(QLatin1Char('\''));
    QByteArray bytes = text.toUtf8();
    if (bytes.contains('"') || bytes.contains(',') || bytes.contains('\n') || bytes.contains('\r'))
        bytes = '"' + bytes.replace("\"", "\"\"") + '"';
    return bytes;
}

QString plain(const QVariant &value)
{
    return value.metaType().id() == QMetaType::QStringList || value.metaType().id() == QMetaType::QVariantList ? value.toStringList().join(QStringLiteral("; ")) : value.toString();
}

// A whole CSV, where a cell may hold line breaks.
QVector<QStringList> readTable(const QByteArray &bytes)
{
    QVector<QStringList> rows;
    const QString text = QString::fromUtf8(bytes.startsWith("\xEF\xBB\xBF") ? bytes.mid(3) : bytes);
    const QString firstLine = text.section(QLatin1Char('\n'), 0, 0);
    const QChar comma = firstLine.count(QLatin1Char(';')) > firstLine.count(QLatin1Char(',')) ? QLatin1Char(';') : firstLine.contains(QLatin1Char('\t')) ? QLatin1Char('\t') : QLatin1Char(',');
    QStringList row;
    QString cell;
    bool quoted = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (quoted) {
            if (c == QLatin1Char('"') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('"')) {
                cell += c;
                ++i;
            } else if (c == QLatin1Char('"')) {
                quoted = false;
            } else {
                cell += c;
            }
        } else if (c == QLatin1Char('"') && cell.isEmpty()) {
            quoted = true;
        } else if (c == comma || c == QLatin1Char('\n')) {
            row << cell;
            cell.clear();
            if (c == QLatin1Char('\n')) {
                if (!(row.size() == 1 && row.first().trimmed().isEmpty()))
                    rows.append(row);
                row.clear();
            }
        } else if (c != QLatin1Char('\r')) {
            cell += c;
        }
    }
    if (!cell.isEmpty() || !row.isEmpty()) {
        row << cell;
        rows.append(row);
    }
    return rows;
}

// Plain text, or the text parts of a message or of the last message of a chat.
QString textOf(const QJsonValue &value, const QString &role = QString())
{
    if (value.isString())
        return value.toString();
    if (value.isObject()) {
        const QJsonObject one = value.toObject();
        return textOf(one.contains(QStringLiteral("content")) ? one["content"] : one["text"]);
    }
    const QJsonArray list = value.toArray();
    if (!list.isEmpty() && list.first().toObject().contains(QStringLiteral("role"))) {
        for (qsizetype i = list.size() - 1; i >= 0; --i) {
            if (role.isEmpty() || list.at(i)["role"].toString() == role)
                return textOf(list.at(i)["content"]);
        }
        return QString();
    }
    QStringList parts;
    for (const QJsonValue &one : list) {
        if (const QString text = textOf(one); !text.isEmpty())
            parts << text;
    }
    return parts.join(QLatin1Char('\n'));
}

QString firstOf(const QJsonObject &row, std::initializer_list<const char *> names)
{
    for (const char *name : names) {
        for (auto it = row.constBegin(); it != row.constEnd(); ++it) {
            if (it.key().compare(QLatin1String(name), Qt::CaseInsensitive) == 0)
                return it.key();
        }
    }
    return QString();
}

QJsonArray message(const char *role, const QString &text, bool withImage)
{
    QJsonArray content;
    if (withImage)
        content.append(QJsonObject{{"type", "image"}});
    content.append(QJsonObject{{"type", "text"}, {"text", text}});
    return {QJsonObject{{"role", role}, {"content", content}}};
}

const char kTrain[] = R"PY(#!/usr/bin/env python3
"""Trains a vision-language model on the better and the worse answers, with TRL (Apache-2.0).

    pip install "trl>=1.0" peft pillow
    python train_dpo.py --model Qwen/Qwen3-VL-2B-Instruct

It is short on purpose, to be changed. TRL's guide: https://huggingface.co/docs/trl/dpo_trainer
"""
import argparse
import json
from pathlib import Path

from datasets import Dataset, Image, Sequence

HERE = Path(__file__).resolve().parent


def load(name):
    """The lines of a file, with the images behind their names."""
    file = HERE / name
    if not file.exists():
        return None
    rows = [json.loads(line) for line in file.read_text(encoding="utf-8").splitlines() if line.strip()]
    for row in rows:
        row["images"] = [str(HERE / image) for image in row["images"]]
    keep = ("images", "prompt", "chosen", "rejected")
    # The parts of a message differ in their fields; as text they fit into one table.
    data = Dataset.from_list([{key: row[key] for key in keep} for row in rows])
    return data.cast_column("images", Sequence(Image()))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--model", required=True)
    parser.add_argument("--output", default=str(HERE / "trained"))
    parser.add_argument("--epochs", type=float, default=3)
    parser.add_argument("--batch", type=int, default=1)
    parser.add_argument("--lr", type=float, default=1e-5)
    parser.add_argument("--look", action="store_true", help="only shows the first line as it is read")
    args = parser.parse_args()
    train, valid = load("train.jsonl"), load("validation.jsonl")
    if args.look:
        print(train, train[0], sep="\n")
        return
    from peft import LoraConfig
    from trl import DPOConfig, DPOTrainer

    settings = DPOConfig(output_dir=args.output, num_train_epochs=args.epochs, per_device_train_batch_size=args.batch, gradient_accumulation_steps=max(1, 8 // args.batch),
                         learning_rate=args.lr, gradient_checkpointing=True, max_length=None, logging_steps=5, eval_strategy="epoch" if valid else "no", save_strategy="epoch", report_to="none")
    trainer = DPOTrainer(model=args.model, args=settings, train_dataset=train, eval_dataset=valid, peft_config=LoraConfig(r=16, lora_alpha=32, target_modules="all-linear", task_type="CAUSAL_LM"))
    trainer.train()
    trainer.save_model(args.output)


if __name__ == "__main__":
    main()
)PY";

} // namespace

IoReport ScreenExport::saveAnswers(const Project &project, const Screen &screen, const QString &file)
{
    IoReport report;
    const ScreenBook &book = project.screens();
    QStringList names;
    for (const ScreenPart &part : screen.parts) {
        if (part.asks())
            names << part.name;
    }
    const bool table = file.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive);
    const bool compares = screen.unit == Screen::Unit::Comparisons;
    // In the order of the images, not of the letters.
    QStringList keys;
    const QMap<QString, QVariantMap> given = book.answers.value(screen.id);
    if (compares) {
        for (const Comparison &one : book.comparisons) {
            if (one.isDecided() || given.contains(one.id))
                keys << one.id;
        }
    } else if (screen.unit == Screen::Unit::Images) {
        for (int frame = 0; frame < project.frameCount(); ++frame) {
            const QString key = project.isVideoSource() ? QStringLiteral("#%1").arg(frame + 1) : project.frameLabel(frame);
            if (given.contains(key))
                keys << key;
        }
    } else {
        keys = given.keys();
        std::sort(keys.begin(), keys.end(), [](const QString &a, const QString &b) { return a.section(QLatin1Char('-'), 0, 0).toInt() < b.section(QLatin1Char('-'), 0, 0).toInt(); });
    }
    QByteArray out;
    const QString about = compares ? QStringLiteral("question") : screen.unit == Screen::Unit::Images ? QStringLiteral("image") : QStringLiteral("frames");
    if (table) {
        QStringList heads{about};
        if (compares)
            heads << QStringLiteral("image") << QStringLiteral("prompt") << QStringLiteral("better_model");
        heads += names;
        for (qsizetype i = 0; i < heads.size(); ++i)
            out += (i ? "," : "") + cell(heads.at(i));
        out += '\n';
    }
    for (const QString &key : std::as_const(keys)) {
        QVariantMap answers = given.value(key);
        const int index = compares ? book.indexOfComparison(key) : -1;
        const Comparison *one = index >= 0 ? &book.comparisons.at(index) : nullptr;
        const QString better = one && one->best >= 0 && one->best < one->answers.size() ? one->answers.at(one->best).from : QString();
        if (table) {
            out += cell(key);
            if (compares)
                out += ',' + cell(one ? one->image : QString()) + ',' + cell(one ? one->prompt : QString()) + ',' + cell(better);
            for (const QString &name : std::as_const(names))
                out += ',' + cell(plain(answers.value(name)));
        } else {
            QJsonObject row{{about, key}, {"answers", QJsonObject::fromVariantMap(answers)}};
            if (one) {
                row["image"] = one->image;
                row["prompt"] = one->prompt;
                row["decision"] = one->equal ? QStringLiteral("equal") : one->allBad ? QStringLiteral("all_bad") : QStringLiteral("better");
                if (!better.isEmpty())
                    row["better_model"] = better;
            }
            out += QJsonDocument(row).toJson(QJsonDocument::Compact);
        }
        out += '\n';
        ++report.frames;
    }
    if (report.frames == 0) {
        report.fail(tr("Nothing was answered on this screen yet."));
        return report;
    }
    report.ok = ExportLoop::writeFile(file, out, &report);
    return report;
}

QVector<Comparison> ScreenExport::readComparisons(const Project &project, const QString &path, int *missing, QString *error)
{
    QVector<Comparison> all;
    *missing = 0;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = tr("Could not read %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
        return all;
    }
    const QByteArray bytes = file.readAll();
    QVector<QJsonObject> rows;
    QStringList order;        // of the columns, which JSON objects do not keep
    if (path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive) || path.endsWith(QLatin1String(".tsv"), Qt::CaseInsensitive)) {
        const QVector<QStringList> table = readTable(bytes);
        if (!table.isEmpty())
            order = table.first();
        for (QString &name : order)
            name = name.trimmed();
        for (qsizetype r = 1; r < table.size(); ++r) {
            QJsonObject row;
            for (qsizetype c = 0; c < order.size() && c < table.at(r).size(); ++c)
                row.insert(order.at(c), table.at(r).at(c));
            rows.append(row);
        }
    } else {
        const QJsonDocument document = QJsonDocument::fromJson(bytes);
        QJsonArray list = document.array();
        if (document.isObject() && document.object().value(QStringLiteral("data")).isArray())
            list = document.object().value(QStringLiteral("data")).toArray();
        for (const QJsonValue &one : std::as_const(list))
            rows.append(one.toObject());
        if (rows.isEmpty()) {
            for (const QByteArray &line : bytes.split('\n')) {
                if (const QJsonObject row = QJsonDocument::fromJson(line).object(); !row.isEmpty())
                    rows.append(row);
            }
        }
        if (!rows.isEmpty())
            order = rows.first().keys();
    }
    if (rows.isEmpty()) {
        *error = tr("There are no questions in this file.");
        return all;
    }
    const QJsonObject &sample = rows.first();
    const QString image = firstOf(sample, {"image", "images", "image_path", "file", "file_name", "filename"}), prompt = firstOf(sample, {"prompt", "question", "instruction", "input", "query"});
    const QString answers = firstOf(sample, {"answers", "responses", "candidates", "completions"}), chosen = firstOf(sample, {"chosen"}), rejected = firstOf(sample, {"rejected"});
    const QString chat = firstOf(sample, {"messages", "conversations"});
    if (prompt.isEmpty() && chosen.isEmpty() && chat.isEmpty()) {
        *error = tr("The file needs a column \"prompt\" or \"question\".");
        return all;
    }
    // One column for each model: those that are nothing else.
    QStringList models;
    static const QSet<QString> others{"id", "index", "source", "dataset", "origin_dataset", "category", "split", "ds_name", "type", "language", "messages", "conversations"};
    for (const QString &name : std::as_const(order)) {
        if (name != image && name != prompt && !others.contains(name.toLower()) && !name.isEmpty())
            models << name;
    }
    if (answers.isEmpty() && (chosen.isEmpty() || rejected.isEmpty()) && models.size() < 2) {
        *error = tr("The file needs \"answers\", or \"chosen\" and \"rejected\", or at least two columns with answers of models.");
        return all;
    }
    QHash<QString, QString> images;
    for (int frame = 0; frame < project.frameCount(); ++frame) {
        images.insert(project.frameLabel(frame).toLower(), project.frameLabel(frame));
        images.insert(QFileInfo(project.frameLabel(frame)).fileName().toLower(), project.frameLabel(frame));
    }
    for (const QJsonObject &row : std::as_const(rows)) {
        Comparison one;
        one.prompt = textOf(prompt.isEmpty() ? chat.isEmpty() ? row[chosen] : row[chat] : row[prompt], QStringLiteral("user")).trimmed();
        const QJsonValue picture = row[image];
        QString name = picture.isArray() ? picture.toArray().at(0).toString() : picture.isObject() ? picture["path"].toString() : picture.toString();
        name.replace(QLatin1Char('\\'), QLatin1Char('/'));
        if (!name.isEmpty()) {
            one.image = images.value(name.toLower(), images.value(name.section(QLatin1Char('/'), -1).toLower()));
            if (one.image.isEmpty()) {
                ++*missing;
                continue;
            }
        }
        if (!answers.isEmpty()) {
            for (const QJsonValue &answer : row[answers].toArray()) {
                const QString from = answer.isObject() ? answer["from"].toString(answer["model"].toString()) : QString();
                one.answers.append({(answer.isObject() && answer.toObject().contains(QStringLiteral("text")) ? answer["text"].toString() : textOf(answer)).trimmed(), from});
            }
        } else if (!chosen.isEmpty() && !rejected.isEmpty()) {
            one.answers = {{textOf(row[chosen], QStringLiteral("assistant")).trimmed(), QStringLiteral("chosen")}, {textOf(row[rejected], QStringLiteral("assistant")).trimmed(), QStringLiteral("rejected")}};
            one.best = 0;
        } else {
            for (const QString &model : std::as_const(models)) {
                if (const QString text = textOf(row[model]).trimmed(); !text.isEmpty())
                    one.answers.append({text, model});
            }
        }
        one.answers.removeIf([](const Comparison::Candidate &candidate) { return candidate.text.isEmpty(); });
        if (one.prompt.isEmpty() || one.answers.size() < 2)
            continue;
        one.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        all.append(one);
    }
    if (all.isEmpty())
        *error = *missing > 0 ? tr("All of the %1 questions are about images that are not in this project.").arg(*missing) : tr("None of the questions has two answers.");
    return all;
}

IoReport ScreenExport::saveForTrl(const Project &project, const TrlOptions &options)
{
    IoReport report;
    const QDir root(options.folder);
    if (root.exists() && !root.isEmpty() && !root.exists(QStringLiteral("train_dpo.py"))) {
        report.fail(tr("%1 is not empty. Choose a new folder.").arg(QDir::toNativeSeparators(options.folder)));
        return report;
    }
    QHash<QString, int> frames;
    for (int frame = 0; frame < project.frameCount(); ++frame)
        frames.insert(project.frameLabel(frame), frame);
    // Questions about one image stay in one part.
    QList<int> used;
    int equal = 0, bad = 0, open = 0;
    const QVector<Comparison> &all = project.screens().comparisons;
    for (const Comparison &one : all) {
        equal += one.equal ? 1 : 0;
        bad += one.allBad ? 1 : 0;
        open += one.isDecided() ? 0 : 1;
        if (one.isDecided() && !one.equal && !one.allBad && frames.contains(one.image) && !used.contains(frames.value(one.image)))
            used << frames.value(one.image);
    }
    std::sort(used.begin(), used.end());
    ExportOptions split;
    split.valSplit = project.datasetSplit().val > 0.0 ? project.datasetSplit().val : options.validation;
    const SplitPlan plan = planSplit(project, used, split);
    QHash<int, DatasetPart> parts;
    for (qsizetype i = 0; i < used.size(); ++i)
        parts.insert(used.at(i), plan.parts.at(i) == DatasetPart::Test ? DatasetPart::Val : plan.parts.at(i));
    if (!root.mkpath(QStringLiteral("images"))) {
        report.fail(tr("Could not make the folder %1.").arg(QDir::toNativeSeparators(options.folder)));
        return report;
    }
    FrameExporter::NameAllocator names;
    QHash<int, QString> written;
    QByteArray lines[2];
    int pairs[2] = {0, 0};
    int at = 0;
    for (const Comparison &one : all) {
        if (options.progress && !options.progress(at++, int(all.size()))) {
            report.fail(QStringLiteral("Cancelled."));
            return report;
        }
        if (!one.isDecided() || one.equal || one.allBad)
            continue;
        const int frame = frames.value(one.image, -1);
        QJsonArray images;
        if (frame >= 0) {
            if (!written.contains(frame)) {
                const QString name = names.claim(QString(), FrameExporter::imageFileName(project, frame));
                QString error;
                if (!FrameExporter::writeFrameImage(project, frame, root.filePath(QStringLiteral("images/") + name), &error)) {
                    report.fail(error);
                    return report;
                }
                written.insert(frame, name);
                ++report.frames;
            }
            images.append(QStringLiteral("images/") + written.value(frame));
        }
        const int part = frame >= 0 && parts.value(frame, DatasetPart::Train) == DatasetPart::Val ? 1 : 0;
        for (int other = 0; other < one.answers.size(); ++other) {
            if (other == one.best || one.answers.at(other).text == one.answers.at(one.best).text)
                continue;
            lines[part] += QJsonDocument(QJsonObject{{"images", images}, {"prompt", message("user", one.prompt, frame >= 0)}, {"chosen", message("assistant", one.answers.at(one.best).text, false)},
                                                     {"rejected", message("assistant", one.answers.at(other).text, false)}}).toJson(QJsonDocument::Compact) + '\n';
            ++pairs[part];
        }
    }
    if (pairs[0] == 0) {
        report.fail(tr("No question has a better answer yet."));
        return report;
    }
    const QByteArray readme = "# Better and worse answers\n\nWritten by PicAnnotate for training by preference (DPO) with TRL.\n\n"
                              "- `train.jsonl`: " + QByteArray::number(pairs[0]) + " pairs\n- `validation.jsonl`: " + QByteArray::number(pairs[1])
                              + " pairs\n- `images/`\n- `train_dpo.py`: loads them, and trains\n\nEach line has `images`, `prompt`, `chosen` and `rejected`, in the form of a chat, as TRL's\n"
                                "`DPOTrainer` reads it for vision-language models. `python train_dpo.py --look --model x` shows how\na line is read.\n";
    if (!ExportLoop::writeFile(root.filePath(QStringLiteral("train.jsonl")), lines[0], &report) || (pairs[1] > 0 && !ExportLoop::writeFile(root.filePath(QStringLiteral("validation.jsonl")), lines[1], &report))
        || !ExportLoop::writeFile(root.filePath(QStringLiteral("train_dpo.py")), QByteArray(kTrain), &report) || !ExportLoop::writeFile(root.filePath(QStringLiteral("README.md")), readme, &report))
        return report;
    report.shapes = pairs[0] + pairs[1];
    for (const auto &[count, text] : {std::pair(open, tr("%1 question(s) are not decided yet.")), std::pair(equal, tr("%1 with equally good answers are left out.")), std::pair(bad, tr("%1 where all answers are bad are left out."))}) {
        if (count > 0)
            report.note(text.arg(count));
    }
    report.ok = true;
    return report;
}
