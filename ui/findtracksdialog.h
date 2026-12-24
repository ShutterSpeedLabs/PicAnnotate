#ifndef FINDTRACKSDIALOG_H
#define FINDTRACKSDIALOG_H

#include "../ai/autotrackrun.h"

#include <QDialog>

class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QSpinBox;

// How the tracks of a video are to be found, see AutoTrackRun.
class FindTracksDialog : public QDialog
{
    Q_OBJECT
public:
    explicit FindTracksDialog(const Project &project, QWidget *parent = nullptr);

    AutoTrackRun::Settings settings() const;

private:
    void refresh();
    void save() const;

    const Project &m_project;
    QRadioButton *m_byDetector;
    QRadioButton *m_byText;
    QLineEdit *m_classes;
    QLineEdit *m_phrases;
    QSpinBox *m_from;
    QSpinBox *m_to;
    QDoubleSpinBox *m_score;
    QDoubleSpinBox *m_seconds;
    QLabel *m_note;
    QPushButton *m_start;
};

#endif // FINDTRACKSDIALOG_H
