#ifndef HISTORYDIALOG_H
#define HISTORYDIALOG_H

#include "../core/edithistory.h"

#include <QDialog>

class QLabel;
class QListWidget;
class QPushButton;

// Edit > History of This Image: every change of the image on screen, with a picture of what
// it did, and any earlier state back again.
class HistoryDialog : public QDialog
{
    Q_OBJECT
public:
    HistoryDialog(const Project &project, const EditHistory &history, QWidget *parent = nullptr);

    void showFrame(int frame);

signals:
    void restoreRequested(int frame, const FrameAnnotations &state, const QDateTime &from);

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void showEntry();

    const Project &m_project;
    const EditHistory &m_history;
    int m_frame = -1;
    QVector<EditHistory::Entry> m_entries;
    QImage m_image;

    QLabel *m_title;
    QListWidget *m_list;
    QLabel *m_picture;
    QLabel *m_about;
    QPushButton *m_restore;
};

#endif // HISTORYDIALOG_H
