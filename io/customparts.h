#ifndef CUSTOMPARTS_H
#define CUSTOMPARTS_H

#include "customformat.h"

// What reading by a custom format and suggesting one have in common.
namespace CustomParts {

inline const QString kEach = QStringLiteral("[]");
inline const QString kEachKey = QStringLiteral("{}");
inline const QString kTogether = QStringLiteral("<>");
inline const QString kKey = QStringLiteral("@key");
inline constexpr QChar kRest(0x2026);    // "3…": the numbers of a row from the third on

QStringList containerOf(const QStringList &path);    // the way as far as its last "each of"
int levelsOf(const QStringList &path);
bool leadsTo(const QStringList &container, const QStringList &deeper);

QString wordsOf(const QJsonValue &value);
QVector<double> numbersOf(const QJsonValue &value);
bool isNumber(const QString &text);
bool isRle(const QJsonValue &value);
bool isPointMap(const QJsonValue &value);

// `strict`: corners in the wrong order are no box, which tells whether they are corners at all.
// `most`: about so many images, for a sample; -1 for all.
QVector<CustomImage> readTree(const CustomFormat &format, const QJsonValue &root, int most, bool strict);

QString endingOf(const QString &file);
bool isNoLabelFile(const QString &file);             // a readme, a list of classes ...
QStringList filesOf(const FolderScan &scan, const DatasetSource &source);
QByteArray bytesOf(const QString &path, QString *error);
QString takenOutFolder(const QStringList &files);
QJsonValue readParquet(const QString &path, const QString &folder, qint64 most, int *images, const std::function<bool(int, int)> &goOn, QString *error);

// Images that are not called by their name but by something in it: 12 is "000012.jpg" or
// "frame_12.png", and dsezjGCE is "video-3-frame-0012-dsezjGCE.jpg"; when only one is.
class ByPart
{
public:
    explicit ByPart(const FolderScan &scan) : m_scan(scan) {}
    QString find(const QString &part, const QString &labelFile);

private:
    const FolderScan &m_scan;
    bool m_ready = false;
    QHash<qint64, QStringList> m_byNumber;
    QHash<QString, QString> m_byWord;    // empty for a word of several images
};

} // namespace CustomParts

#endif // CUSTOMPARTS_H
