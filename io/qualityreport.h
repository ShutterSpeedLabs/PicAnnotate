#ifndef QUALITYREPORT_H
#define QUALITYREPORT_H

#include "qualitycheck.h"

#include <QByteArray>

// What a check found, for others to read without the program.
namespace QualityReport {

// One page with the first pictures of every finding inside, so it can be sent as one file.
QByteArray toHtml(const Project &project, const QVector<QualityCheck::Finding> &findings,
                  const std::function<bool(int done, int total)> &progress = {}, int picturesEach = 12);
// A line for every image or label.
QByteArray toCsv(const Project &project, const QVector<QualityCheck::Finding> &findings);

} // namespace QualityReport

#endif // QUALITYREPORT_H
