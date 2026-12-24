#ifndef GALLERY_H
#define GALLERY_H

#include <QAbstractListModel>
#include <QListView>
#include <QVector>

class Project;
class QTimer;
class Thumbnails;

// One picture of the grid: an image, or an object on one.
struct GalleryItem
{
    int frame = -1;
    QString shape;    // AnnoShape::ref(); empty for the whole image
    QString note;     // shown below the name
    bool operator==(const GalleryItem &other) const { return frame == other.frame && shape == other.shape; }
};

class GalleryModel : public QAbstractListModel
{
    Q_OBJECT
public:
    explicit GalleryModel(const Project &project, QObject *parent = nullptr);

    void setItems(const QVector<GalleryItem> &items);
    const QVector<GalleryItem> &items() const { return m_items; }
    void removeItems(const QVector<GalleryItem> &gone);
    // Labels, tags or marks have changed: everything is painted from the project anew.
    void refresh();

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;

private:
    const Project &m_project;
    QVector<GalleryItem> m_items;
};

// The grid itself. Pictures are made when they come into sight, so a hundred thousand
// images are no more work than ten.
class GalleryView : public QListView
{
    Q_OBJECT
public:
    GalleryView(const Project &project, Thumbnails *thumbnails, QWidget *parent = nullptr);

    GalleryModel *gallery() const { return m_model; }
    void setItems(const QVector<GalleryItem> &items);
    // What is chosen, in the order of the grid.
    QVector<GalleryItem> chosen() const;

    int pictureSize() const { return m_size; }
    void setPictureSize(int side);
    void setShowsLabels(bool on);
    bool showsLabels() const { return m_labels; }

signals:
    void opened(const GalleryItem &item);      // clicked: to be shown in the main window
    void chosenChanged();
    void pictureSizeChanged(int side);

protected:
    void wheelEvent(QWheelEvent *event) override;

private:
    class Delegate;
    const Project &m_project;
    Thumbnails *m_thumbnails;
    GalleryModel *m_model;
    QTimer *m_repaint;
    int m_size = 150;
    bool m_labels = true;
};

#endif // GALLERY_H
