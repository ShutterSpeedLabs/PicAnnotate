#ifndef SOUNDEXPORT_H
#define SOUNDEXPORT_H

#include "../core/soundproject.h"
#include "datasetformat.h"

#include <QString>
#include <QVector>

#include <functional>

// Labels of recordings to files, and from some of them.
namespace SoundExport {

enum class Format {
    JsonLines,        // one line for each mark
    CvatTsv,          // CVAT's Generic TSV 1.0
    Audacity,         // a label track for each recording
    Srt,              // subtitles for each recording
    Rttm,             // who speaks when, as programs that measure it read it
    SpeechLists       // cut-out WAV files with their texts, for training speech recognition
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
    bool onlyDone = false;
    bool drafts = false;            // also texts that nobody has checked
    double validation = 0.1;        // SpeechLists: share of the recordings
    std::function<bool(int, int)> progress;
};
IoReport save(const SoundProject &project, Format format, const Options &options);

// CVAT's table, Audacity's labels, SRT or RTTM into the project; recordings are found by
// their names, or for files without one by the name of the file itself. Returns the number
// of marks, or -1 with a reason.
int read(SoundProject *project, const QString &file, QString *error);

QString clock(double seconds, QChar point = QLatin1Char('.'));   // 00:01:02.345
double seconds(const QString &clock, bool *ok);

} // namespace SoundExport

#endif // SOUNDEXPORT_H
