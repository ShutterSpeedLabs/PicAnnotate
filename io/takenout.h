#ifndef TAKENOUT_H
#define TAKENOUT_H

#include <QString>
#include <QStringList>

// Images that lie inside a dataset's files, as in Parquet and TFRecord, are taken out into a
// folder of the program's own, the same one for the same files. Nothing is written beside the
// dataset.
namespace TakenOut {

// The folder for these files. It is not made yet.
QString folderFor(const QStringList &files);

// Makes it, and notes in it whose images they are.
bool make(const QString &folder, const QStringList &files);

// The files that the images in this folder came from, or empty when it is no such folder.
QStringList originsOf(const QString &folder);

} // namespace TakenOut

#endif // TAKENOUT_H
