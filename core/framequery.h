#ifndef FRAMEQUERY_H
#define FRAMEQUERY_H

#include <QHash>
#include <QList>
#include <QPair>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>
#include <optional>

class AnnoShape;
class Project;

// Finds images, or objects on them, by rules in words:
//
//   car                              images with a car
//   car >= 3 and not person          at least three cars and nobody
//   car(width < 20 and colour = red) a red car less than 20 pixels wide
//   "traffic light" or truck         names of several words in quotes
//   part = val  state = "needs fixing"  tag = night  name = clip_01*
//   finding = blurred  like = "a street at night"
//
// Rules beside each other are all to be true. Every rule about an object holds for an image
// when some object on it fits.
class FrameQuery
{
public:
    // What the project itself does not know.
    struct Context
    {
        std::function<int(int frame)> predictions;                    // waiting on a frame
        std::function<QSet<QString>(int frame)> findings;             // ids of the quality check
        QHash<QString, QSet<int>> like;                               // per phrase of likePhrases()
    };

    FrameQuery() = default;
    // Nothing with a reason when `text` cannot be read, or asks for a class or a field that
    // the project does not have. An empty text finds everything.
    static std::optional<FrameQuery> read(const QString &text, const Project &project, QString *error);

    bool isEmpty() const { return !m_root; }
    // Phrases that a model has to look for first, see Context::like.
    QStringList likePhrases() const { return m_like; }
    // Whether it asks for findings of the quality check, which takes reading every image.
    bool asksForFindings() const { return m_asksForFindings; }

    bool matchesFrame(const Project &project, const Context &context, int frame) const;
    QList<int> frames(const Project &project, const Context &context) const;
    // Objects: the frame, and which of Project::resolvedShapes(). Rules about an object are
    // then about this one, and "car >= 3" still about its image.
    QVector<QPair<int, int>> objects(const Project &project, const Context &context, int most = -1) const;

    // `text` as one name in a search: in quotes where it has to be.
    static QString quoted(const QString &text);
    // The words for rules, with what each means, for a help text.
    static QVector<QPair<QString, QString>> help();

private:
    struct Node;
    struct Reader;
    struct Subject;
    static bool matches(const Node &node, const Subject &subject);
    static bool matchesOne(const Node &node, const Subject &subject);

    std::shared_ptr<const Node> m_root;
    QStringList m_like;
    bool m_asksForFindings = false;
};

#endif // FRAMEQUERY_H
