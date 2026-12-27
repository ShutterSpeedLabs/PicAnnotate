#ifndef VIDEOSDIALOG_H
#define VIDEOSDIALOG_H

#include <QDialog>
#include <QStringList>
#include <QWidget>

class QLabel;
class QListWidget;
class QRadioButton;

// The videos of a folder, one below the other: which of them has labels, and which is open.
// Each has a project of its own, "clip.json" beside "clip.mp4"; Dataset > Merge puts them
// together for an export.
class VideoList : public QWidget
{
    Q_OBJECT
public:
    explicit VideoList(QWidget *parent = nullptr);

    static QStringList suffixes();
    static QStringList videosIn(const QString &folder);    // whole paths, also from folders below
    // The project beside a video, or nothing.
    static QString projectOf(const QString &video);
    static QString projectNameFor(const QString &video);   // what it is to be called

    void setFolder(const QString &folder, const QStringList &videos);
    void setCurrent(const QString &video);
    void refresh();
    QString first() const;         // without labels, or the first of all

signals:
    void wanted(const QString &video);

private:
    QString m_folder;
    QStringList m_videos;
    QString m_current;
    QLabel *m_about;
    QListWidget *m_list;
};

// A folder with nothing but videos: stay they videos, or are images taken out of them?
class VideosDialog : public QDialog
{
    Q_OBJECT
public:
    VideosDialog(const QString &folder, const QStringList &videos, QWidget *parent = nullptr);
    bool keepsVideos() const;

    struct Advice
    {
        bool keep = true;
        QString why;
    };
    // By how many there are and how long they are; `seconds` 0 when that is not known.
    static Advice advice(int videos, double seconds);

private:
    QRadioButton *m_keep;
    QRadioButton *m_images;
};

#endif // VIDEOSDIALOG_H
