#ifndef OUTLINEDIALOG_H
#define OUTLINEDIALOG_H

#include "../ai/outlinerun.h"

#include <QDialog>

class QComboBox;
class QLabel;
class QPushButton;
class QRadioButton;

// Which boxes SAM turns into outlines: the selected ones, those of this image, or all.
class OutlineDialog : public QDialog
{
    Q_OBJECT
public:
    OutlineDialog(const Project &project, const QStringList &selectedIds, QWidget *parent = nullptr);

    OutlineRun::Selection selection() const;

private:
    void refresh();

    const Project &m_project;
    QStringList m_selected;
    QRadioButton *m_theSelected;
    QRadioButton *m_thisImage;
    QRadioButton *m_allImages;
    QComboBox *m_class;
    QPushButton *m_start;
};

#endif // OUTLINEDIALOG_H
