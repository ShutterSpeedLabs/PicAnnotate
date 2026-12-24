#ifndef AIFINDDIALOG_H
#define AIFINDDIALOG_H

#include "../ai/vlmfinder.h"

#include <QDialog>

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QRadioButton;
class ServerChooser;

// AI > Boxes and Classes by an AI Model: what to look for, on which images, and with which
// model. Boxes come as predictions; classes of images are shown before they are taken.
class AiFindDialog : public QDialog
{
    Q_OBJECT
public:
    enum Where { ThisImage, Unlabelled, AllImages };
    AiFindDialog(const Project &project, QWidget *parent = nullptr);

    void refresh();
    VlmFindRun::Setup setup() const;
    QList<int> frames() const;
    void setNote(const QString &text);

signals:
    void runRequested();

protected:
    void showEvent(QShowEvent *event) override;

private:
    void updateState();

    const Project &m_project;
    QRadioButton *m_boxes;
    QRadioButton *m_classes;
    QPlainTextEdit *m_words;
    QLineEdit *m_about;
    QComboBox *m_where;
    ServerChooser *m_chooser;
    QLabel *m_warning;
    QLabel *m_note;
    QPushButton *m_run;
    bool m_edited = false;
};

#endif // AIFINDDIALOG_H
