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
    Skipped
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

    // Shapes or text: anything a person wrote on this frame.
    bool hasContent() const { return !m_shapes.isEmpty() || !m_texts.isEmpty(); }

    // Pixel size of the frame these shapes were drawn on. Every dataset writer
    // needs it — COCO records it, YOLO normalises by it — and recovering it
    // later means decoding the source again, so it is stored with the shapes.
    QSize imageSize() const { return m_imageSize; }
    void setImageSize(const QSize &size) { m_imageSize = size; }
    bool hasImageSize() const { return m_imageSize.isValid() && !m_imageSize.isEmpty(); }

    ReviewStatus status() const { return m_status; }
    void setStatus(ReviewStatus status) { m_status = status; }

    QJsonObject toJson() const;
    static FrameAnnotations fromJson(const QJsonObject &obj);

private:
    QVector<AnnoShape> m_shapes;
    QVector<ImageText> m_texts;
    QSize m_imageSize;
    ReviewStatus m_status = ReviewStatus::Unlabeled;
};

#endif // FRAMEANNOTATIONS_H
