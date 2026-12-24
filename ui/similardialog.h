#ifndef SIMILARDIALOG_H
#define SIMILARDIALOG_H

#include "../ai/imageindex.h"

#include <QDialog>

#include <functional>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTimer;
struct ImageClassSet;

// AI > Find Similar Images: images like the one that is shown, images that show what the
// words say, or those that are worth labelling first. Stays open beside the main window.
class SimilarDialog : public QDialog
{
    Q_OBJECT
public:
    using NameOf = std::function<QString(int frame)>;
    // A small picture of a frame, at most `size` large.
    using ThumbnailOf = std::function<QImage(int frame, const QSize &size)>;

    SimilarDialog(const NameOf &nameOf, const ThumbnailOf &thumbnailOf, QWidget *parent = nullptr);

    SimilarImages::Question question(int shownFrame) const;
    void setClasses(const ImageClassSet &classes);

    void setMatches(const QVector<ImageIndex::Match> &matches);
    void setNote(const QString &text);
    // What is chosen in the list, or everything in it when nothing is.
    QList<int> chosenFrames() const;

signals:
    void askRequested();
    void frameRequested(int frame);
    void showOnlyRequested(const QList<int> &frames, const QString &title);
    // Gives the images this class of a whole image.
    void classRequested(const QList<int> &frames, int classId);

private:
    void refresh();
    void loadThumbnail();
    QString title() const;

    NameOf m_nameOf;
    ThumbnailOf m_thumbnailOf;
    SimilarImages::Question::Kind m_shown = SimilarImages::Question::Kind::LikeFrame;
    QString m_shownWords;
    int m_nextThumbnail = 0;

    QComboBox *m_kind;
    QLineEdit *m_words;
    QSpinBox *m_count;
    QPushButton *m_ask;
    QLabel *m_note;
    QListWidget *m_list;
    QPushButton *m_only;
    QComboBox *m_classes;
    QPushButton *m_give;
    QTimer *m_thumbnails;
};

#endif // SIMILARDIALOG_H
