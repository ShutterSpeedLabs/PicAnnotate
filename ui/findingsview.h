#ifndef FINDINGSVIEW_H
#define FINDINGSVIEW_H

#include "../io/qualitycheck.h"

#include <QWidget>

class GalleryView;
class Project;
class QLabel;
class QListWidget;
class QPushButton;
class Thumbnails;

// What a check found: the findings on the left, and the images or objects of the chosen
// one as small pictures, with what can be done about them below.
class FindingsView : public QWidget
{
    Q_OBJECT
public:
    FindingsView(const Project &project, Thumbnails *thumbnails, QWidget *parent = nullptr);

    void setFindings(const QVector<QualityCheck::Finding> &findings);
    const QVector<QualityCheck::Finding> &findings() const { return m_findings; }
    void setPlaceholder(const QString &text);
    void select(const QString &id);
    QString currentId() const;
    // What is chosen in the grid, or all of the finding when nothing is.
    QVector<QualityCheck::Item> chosen() const;
    void removeItems(const QString &id, const QVector<QualityCheck::Item> &items);
    void refresh();

    // What the button that puts things right says for a finding; empty when there is none.
    static QString correctionFor(const QString &id);

signals:
    void opened(const QualityCheck::Item &item);
    void leaveOutRequested(const QString &id, const QVector<QualityCheck::Item> &items);
    void tagRequested(const QString &id, const QVector<QualityCheck::Item> &items);
    void correctRequested(const QString &id, const QVector<QualityCheck::Item> &items);
    void rightRequested(const QString &id, const QVector<QualityCheck::Item> &items);
    void showOnlyRequested(const QList<int> &frames, const QString &title);

private:
    const QualityCheck::Finding *current() const;
    void fillList();
    void showCurrent();
    void updateButtons();

    const Project &m_project;
    QVector<QualityCheck::Finding> m_findings;
    QListWidget *m_list;
    QLabel *m_placeholder;
    QLabel *m_title;
    QLabel *m_detail;
    GalleryView *m_grid;
    QPushButton *m_leaveOut;
    QPushButton *m_correct;
    QPushButton *m_right;
    QPushButton *m_tag;
    QPushButton *m_only;
    QPushButton *m_other;
    QWidget *m_side;
};

#endif // FINDINGSVIEW_H
