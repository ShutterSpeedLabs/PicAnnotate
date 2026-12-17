#include "frameexporter.h"
#include "datasetformat.h"

#include "../core/project.h"

#include <QFile>
#include <QFileInfo>
#include <QImage>

#include <cmath>
#include <random>

namespace FrameExporter {

QString imageFileName(const Project &project, int index)
{
    const QString sourceFile = project.framePath(index);
    if (!sourceFile.isEmpty())
        return QFileInfo(sourceFile).fileName();

    // Video frames have no file of their own, so mint a stable, sortable name.
    return QStringLiteral("frame_%1.png").arg(index, 6, 10, QChar('0'));
}

bool writeFrameImage(const Project &project, int index, const QString &destPath, QString *error)
{
    const QString sourceFile = project.framePath(index);

    if (!sourceFile.isEmpty()) {
        if (QFileInfo(sourceFile).canonicalFilePath() == QFileInfo(destPath).canonicalFilePath())
            return true;
        if (QFile::exists(destPath))
            QFile::remove(destPath);
        if (QFile::copy(sourceFile, destPath))
            return true;
        if (error)
            *error = QStringLiteral("Could not copy %1").arg(sourceFile);
        return false;
    }

    const QImage frame = project.frameAt(index);
    if (frame.isNull()) {
        if (error)
            *error = QStringLiteral("Frame %1 could not be decoded").arg(index);
        return false;
    }

    if (!frame.save(destPath)) {
        if (error)
            *error = QStringLiteral("Could not write %1").arg(destPath);
        return false;
    }
    return true;
}

QList<int> framesToExport(const Project &project, const ExportOptions &options)
{
    if (options.emptyFrames == ExportOptions::EmptyFrames::All) {
        QList<int> all;
        const int count = project.frameCount();
        all.reserve(count);
        for (int i = 0; i < count; ++i)
            all.append(i);
        return all;
    }

    QList<int> frames = project.annotatedFrameIndices();
    if (options.emptyFrames == ExportOptions::EmptyFrames::ReviewedOnly) {
        const QList<int> reviewed = project.framesWithStatus(ReviewStatus::Completed);
        frames.append(reviewed);
        std::sort(frames.begin(), frames.end());
        frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
        return frames;
    }

    std::sort(frames.begin(), frames.end());
    return frames;
}

QString splitName(Split split)
{
    switch (split) {
    case Split::Val:
        return QStringLiteral("val");
    case Split::Test:
        return QStringLiteral("test");
    case Split::Train:
        break;
    }
    return QStringLiteral("train");
}

QVector<Split> assignSplits(const Project &project, const QList<int> &frames,
                            const ExportOptions &options)
{
    const int n = frames.size();
    QVector<Split> result(n, Split::Train);
    if (n == 0 || !options.hasSplits())
        return result;

    const double val = qBound(0.0, options.valSplit, 1.0);
    const double test = qBound(0.0, options.testSplit, 1.0);
    const auto targetFor = [n](double fraction) {
        if (fraction <= 0.0)
            return 0;
        // A requested split gets at least one frame once there are a few.
        return qMax(n >= 3 ? 1 : 0, static_cast<int>(std::lround(n * fraction)));
    };
    // Never hold everything out: at least one frame stays in train.
    const int testTarget = qMin(targetFor(test), n - 1);
    const int valTarget = qMin(targetFor(val), n - 1 - testTarget);

    // Positions in `frames` that move together.
    QVector<QVector<int>> groups;
    if (project.isVideoSource()) {
        const double fps = project.frameRate();
        const int window = fps > 0.0 ? qMax(1, static_cast<int>(std::lround(fps * 2.0))) : 50;
        int currentWindow = -1;
        for (int i = 0; i < n; ++i) {
            const int w = frames.at(i) / window;
            if (w != currentWindow) {
                groups.append(QVector<int>());
                currentWindow = w;
            }
            groups.last().append(i);
        }
    } else {
        groups.reserve(n);
        for (int i = 0; i < n; ++i)
            groups.append(QVector<int>{i});
    }

    // Fisher-Yates driven by mt19937, whose sequence the standard fixes;
    // std::shuffle's algorithm is left to each library.
    std::mt19937 rng(options.splitSeed);
    for (int i = int(groups.size()) - 1; i > 0; --i) {
        const int j = static_cast<int>(rng() % static_cast<quint32>(i + 1));
        std::swap(groups[i], groups[j]);
    }

    int testCount = 0;
    int valCount = 0;
    for (const QVector<int> &group : std::as_const(groups)) {
        const int size = int(group.size());
        const int testDeficit = testTarget - testCount;
        const int valDeficit = valTarget - valCount;

        // A group goes where at least half of it is still wanted.
        Split split = Split::Train;
        if (testDeficit > 0 && testDeficit >= valDeficit && testDeficit * 2 >= size)
            split = Split::Test;
        else if (valDeficit > 0 && valDeficit * 2 >= size)
            split = Split::Val;
        else if (testDeficit > 0 && testDeficit * 2 >= size)
            split = Split::Test;

        if (split == Split::Test)
            testCount += size;
        else if (split == Split::Val)
            valCount += size;
        for (int position : group)
            result[position] = split;
    }
    return result;
}

QString NameAllocator::claim(const QString &folder, const QString &fileName)
{
    QSet<QString> &used = m_used[folder];
    const QFileInfo info(fileName);
    const QString stem = info.completeBaseName();
    const QString suffix = info.suffix();

    QString candidateStem = stem;
    for (int n = 1; used.contains(candidateStem.toLower()); ++n)
        candidateStem = QStringLiteral("%1_%2").arg(stem).arg(n);

    used.insert(candidateStem.toLower());
    if (candidateStem == stem)
        return fileName;

    ++m_renamed;
    return suffix.isEmpty() ? candidateStem : candidateStem + QLatin1Char('.') + suffix;
}

} // namespace FrameExporter
