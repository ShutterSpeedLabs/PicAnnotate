#ifndef FRAMEANNOTATIONS_H
#define FRAMEANNOTATIONS_H

#include "annoshape.h"
#include "imagetext.h"

#include <QHash>
#include <QSize>
#include <QVector>

class QJsonObject;

enum class ReviewStatus {
    Unlabeled,
    InProgress,
    Completed,
    Skipped,
    // What somebody said who looked at a frame that was done.
    NeedsFix,
    Checked
};

// How two objects on one image belong together: "rides", "holds". From the first to the
// second, by AnnoShape::ref().
struct ShapeLink
{
    QString from;
    QString to;
    QString name;
    bool operator==(const ShapeLink &other) const { return from == other.from && to == other.to && name == other.name; }
};

class FrameAnnotations
{
public:
    const QVector<AnnoShape> &shapes() const { return m_shapes; }

    void addShape(const AnnoShape &shape);
    void insertShape(int index, const AnnoShape &shape);
    bool removeShapeAt(int index);
    bool replaceShapeAt(int index, const AnnoShape &shape);
    const AnnoShape *shapeAt(int index) const;
    int indexOfShapeId(const QString &id) const;
    bool isEmpty() const { return m_shapes.isEmpty(); }

    // Captions, questions with answers and OCR text about the whole image.
    const QVector<ImageText> &texts() const { return m_texts; }
    void setTexts(const QVector<ImageText> &texts) { m_texts = texts; }

    // Classes of the image as a whole ("night", "rain"), as ids in the project's
    // image schema. Sorted, each at most once.
    const QVector<int> &imageClasses() const { return m_imageClasses; }
    void setImageClasses(QVector<int> classIds);

    const QVector<ShapeLink> &links() const { return m_links; }
    void setLinks(const QVector<ShapeLink> &links) { m_links = links; }
    // Objects are called something else now, by what they were called: a box that became a
    // track. With an empty name it is gone, and its links with it. False when no link of
    // this image is about any of them.
    bool relink(const QHash<QString, QString> &names);

    // Words to sort images by, such as "from the north" or "ask Ravi". They are no classes:
    // no export writes them. Sorted, each at most once whatever its capitals.
    const QStringList &tags() const { return m_tags; }
    void setTags(const QStringList &tags);
    bool hasTag(const QString &tag) const { return m_tags.contains(tag, Qt::CaseInsensitive); }

    // What is said about the image as a whole, by the names in ImageClassSet::fields.
    const QVariantMap &fields() const { return m_fields; }
    void setFields(const QVariantMap &fields) { m_fields = fields; }

    // Left out of every export and training, though it stays in the project: a blurred
    // image, or one that is there twice. `why` is for people.
    bool isLeftOut() const { return m_leftOut; }
    const QString &leftOutWhy() const { return m_leftOutWhy; }
    void setLeftOut(bool leftOut, const QString &why = QString())
    {
        m_leftOut = leftOut;
        m_leftOutWhy = leftOut ? why : QString();
    }

    // Takes over what sorts the image rather than labels it: its tags, whether it is left
    // out, its size. For when the labels are replaced or cleared.
    void keepSortingOf(const FrameAnnotations &other);

    // Shapes, text or image classes: anything a person wrote on this frame.
    bool hasContent() const
    {
        return !m_shapes.isEmpty() || !m_texts.isEmpty() || !m_imageClasses.isEmpty() || !m_fields.isEmpty();
    }

    // Every object of every class on this frame has its shape, so a class with
    // none is really not there. Kept apart from status(): a frame can be done
    // with its caption written and no box drawn, and a training set must not
    // read that as "there is nothing here".
    bool boxesComplete() const { return m_boxesComplete; }
    void setBoxesComplete(bool complete) { m_boxesComplete = complete; }

    // Sets the status, and with it whether the boxes are complete: a frame marked
    // done is, except when it holds only text or image classes. `shapesFromTracks` says
    // whether tracks put shapes on it, which this class cannot see.
    void markDone(bool done, bool shapesFromTracks);

    // Anything a person decided or wrote, as opposed to a frame that was only
    // looked at (which records its size).
    bool isWorthKeeping() const
    {
        return hasContent() || m_boxesComplete || m_status != ReviewStatus::Unlabeled || m_leftOut || !m_tags.isEmpty();
    }

    // Pixel size of the frame these shapes were drawn on. Every dataset writer
    // needs it — COCO records it, YOLO normalises by it — and recovering it
    // later means decoding the source again, so it is stored with the shapes.
    QSize imageSize() const { return m_imageSize; }
    void setImageSize(const QSize &size) { m_imageSize = size; }
    bool hasImageSize() const { return m_imageSize.isValid() && !m_imageSize.isEmpty(); }

    ReviewStatus status() const { return m_status; }
    void setStatus(ReviewStatus status) { m_status = status; }
    // Done, whether somebody has checked it or not.
    bool isDone() const { return m_status == ReviewStatus::Completed || m_status == ReviewStatus::Checked; }

    // What there is to fix, for whoever does it.
    const QString &reviewNote() const { return m_reviewNote; }
    void setReviewNote(const QString &note) { m_reviewNote = note; }

    QJsonObject toJson() const;
    static FrameAnnotations fromJson(const QJsonObject &obj);

private:
    QVector<AnnoShape> m_shapes;
    QVector<ImageText> m_texts;
    QVector<int> m_imageClasses;
    QSize m_imageSize;
    ReviewStatus m_status = ReviewStatus::Unlabeled;
    QString m_reviewNote;
    QVector<ShapeLink> m_links;
    QStringList m_tags;
    QVariantMap m_fields;
    QString m_leftOutWhy;
    bool m_leftOut = false;
    bool m_boxesComplete = false;
};

#endif // FRAMEANNOTATIONS_H
