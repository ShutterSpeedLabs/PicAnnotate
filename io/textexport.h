#ifndef TEXTEXPORT_H
#define TEXTEXPORT_H

#include "../core/textproject.h"
#include "datasetformat.h"

#include <QString>
#include <QVector>

#include <functional>

// Questions with answers about texts, to files that programs for fine-tuning language models read.
namespace TextExport {

enum class Format {
    Chat,       // a line for each: {"messages": [...]}; TRL, Unsloth, Axolotl, LLaMA-Factory
    Alpaca,     // {"instruction", "input", "output"}
    Table       // CSV, to look through
};
struct FormatInfo
{
    Format format;
    QString id;
    QString name;
    QString about;
};
QVector<FormatInfo> formats();

struct Options
{
    QString folder;
    bool drafts = false;            // also what nobody has checked
    bool withText = false;          // the text goes along with each question
    double validation = 0.1;        // share of the texts; all questions about one stay together
    std::function<bool(int, int)> progress;
};
IoReport save(const TextProject &project, Format format, const Options &options);

// The part of a long text that has most of the words of a question and its answer.
QString passageFor(const QString &text, const TextPair &pair, int most = 6000);

} // namespace TextExport

#endif // TEXTEXPORT_H
