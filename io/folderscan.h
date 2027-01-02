#ifndef FOLDERSCAN_H
#define FOLDERSCAN_H

#include "../core/datasetsplit.h"

#include <QByteArray>
#include <QHash>
#include <QJsonValue>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>
#include <mutex>
#include <optional>

// What kind of labels a JSON file holds, from its first keys.
enum class JsonKind { Other, Coco, Scalabel, LabelMe, LabelStudio, LabelStudioMin };

// The files under one folder, read once and shared by everything that works out
// what dataset the folder is and by the reader that then loads it.
//
// All paths are relative to root(), with forward slashes. Lookups ignore case,
// as Windows does.
class FolderScan
{
public:
    using Progress = std::function<bool(int done, int total)>;   // total 0: unknown

    // Null when cancelled.
    static std::shared_ptr<FolderScan> read(const QString &folder, const Progress &progress = {});

    // For a folder of images whose labels lie beside it rather than in it: a
    // coco.json one level up, labels/train for images/train. Only the images in
    // `folder` are listed. Looks in the folders above it, `levels` of them at
    // most. Null when there is nothing of the kind.
    static std::shared_ptr<FolderScan> readWithLabelsBeside(const QString &folder, int levels,
                                                            const Progress &progress = {});

    QString root() const { return m_root; }
    QString absolute(const QString &relative) const;

    // Whether there is such an image: its path, whatever its capitals.
    bool hasImage(const QString &relative) const { return m_imageByPath.contains(relative.toLower()); }

    // Folders that were not looked through, as their dataset says itself what is in them: the
    // million frames of nuImages that nobody has labelled.
    const QStringList &leftAside() const { return m_leftAside; }

    // True for readWithLabelsBeside(): labels of images elsewhere are no loss.
    bool isPartial() const { return m_partial; }

    // Folder -> file names, sorted as people read numbers.
    const QMap<QString, QStringList> &images() const { return m_images; }
    int imageCount() const { return m_imageCount; }
    // The same for one label extension, lower-case: "json", "xml", "txt" ...
    QMap<QString, QStringList> files(const QString &extension) const { return m_files.value(extension); }

    // Images a label file may mean by `name`, best first: the very path it names,
    // seen from the label file or the root; then the same file name; then the same
    // name with another extension. `labelFile` is relative to root().
    struct Match
    {
        QString path;
        bool exact = false;   // the path the label file names, not just the name
        int kinship = 0;      // how much the folders have in common with the label's
    };
    QVector<Match> findImages(const QString &name, const QString &labelFile) const;

    JsonKind jsonKind(const QString &file) const;

    // For formats with one label file per image: the folders of such files, which
    // `isIt` recognises from some of them (nothing: this file does not tell).
    // Folders that make up one dataset are one set: train, val and test, or a
    // folder per video. Two sets of labels for the same images stay two. When it
    // cannot be told, there is a last set with all of them.
    struct LabelSet
    {
        QString name;
        QStringList folders;
        int files = 0;
    };
    QVector<LabelSet> labelSets(const QString &extension,
                                const std::function<std::optional<bool>(const QString &file)> &isIt) const;

    QByteArray head(const QString &file, int bytes = 2048) const;

private:
    void add(const QString &relative);
    void finish();

    QString m_root;
    bool m_partial = false;
    int m_imageCount = 0;
    QStringList m_leftAside;
    QMap<QString, QStringList> m_images;
    QHash<QString, QMap<QString, QStringList>> m_files;
    QHash<QString, QString> m_imageByPath;             // lower-case path -> path
    QHash<QString, QStringList> m_imagesByStem;        // lower-case stem -> paths
    mutable std::mutex m_kindMutex;
    mutable QHash<QString, JsonKind> m_kinds;
};

// Names that say which part of a dataset something belongs to.
namespace DatasetPath {

// "images/train", "instances_val2017.json", "video_thermal_test": the part named
// last wins. Nothing when no part is named.
std::optional<DatasetPart> partOf(const QString &path);

// The path without those names, so that images_thermal_train/coco.json and
// images_thermal_val/coco.json give one and the same.
QString withoutPart(const QString &path);

QString join(const QString &folder, const QString &name);   // "" for the root
QString folderOf(const QString &path);   // "" for a file in the root
QString stemOf(const QString &path);     // file name without its extension

// The name of a file as a label file gives it, for opening it below the dataset's folder.
// Empty for one that leads anywhere else: another drive, a folder above, or the server of a
// stranger, which Windows would sign in to.
QString inside(const QString &name);

// What a JSON file identifies something by. COCO counts, but others write "frankfurt_000294"
// or numbers too long for an int. Empty without one.
QString idOf(const QJsonValue &value);

// The deepest folder that holds every one of the paths; "" for the root.
QString commonFolder(const QStringList &paths);

// test_000, test_001 ... or cam1, cam2: folders that hold one video or camera
// each, not classes and not versions of the same images. Up to ten bare digits
// may well be classes: handwritten numbers are.
bool looksLikeSequences(const QStringList &folderNames);

// A short name for a set of labels, from the path withoutPart() gives: the words
// that say something, so "images_thermal" for images_thermal/coco.json.
QString describe(const QString &path);

// Folders that hold pictures of labels rather than images to label.
bool looksLikeMasks(const QString &folder);
// The part of a folder that it does not share with another: the name of the whole dataset says
// nothing about one folder in it.
QString belowShared(const QString &folder, const QString &other);

} // namespace DatasetPath

#endif // FOLDERSCAN_H
