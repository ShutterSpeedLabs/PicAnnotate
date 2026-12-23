#ifndef FOLLOWDIALOG_H
#define FOLLOWDIALOG_H

#include "../ai/followrun.h"

#include <QDialog>

class QComboBox;
class QLabel;
class QPushButton;
class QRadioButton;
class QSpinBox;

// How far and how the selected shapes are to be followed, see FollowRun.
class FollowDialog : public QDialog
{
    Q_OBJECT
public:
    // `shapes` are the indices of shapes on the current frame.
    FollowDialog(const Project &project, const QVector<int> &shapes, QWidget *parent = nullptr);

    FollowRun::Settings settings() const;

signals:
    // Another model is wanted than those that are here.
    void modelsRequested();

private:
    void refresh();

    const Project &m_project;
    QStringList m_shapes;
    int m_from = 0;
    bool m_boxTrack = false;      // a track of boxes is among them, which stays one
    bool m_noOutline = false;     // or a class that may not be an outline
    QComboBox *m_model;
    QRadioButton *m_forward;
    QRadioButton *m_backward;
    QSpinBox *m_to;
    QRadioButton *m_outlines;
    QRadioButton *m_boxes;
    QLabel *m_note;
    QPushButton *m_start;
};

#endif // FOLLOWDIALOG_H
