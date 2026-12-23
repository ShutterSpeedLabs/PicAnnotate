#ifndef FRAMEANNOTATIONS_H
#define FRAMEANNOTATIONS_H

#include "annoshape.h"
#include "imagetext.h"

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

    // Shapes, text or image classes: anything a person wrote on this frame.
    bool hasContent() const
    {
        return !m_shapes.isEmpty() || !m_texts.isEmpty() || !m_imageClasses.isEmpty();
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
        return hasContent() || m_boxesComplete || m_status != ReviewStatus::Unlabeled;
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
    bool m_boxesComplete = false;
};

#endif // FRAMEANNOTATIONS_H
