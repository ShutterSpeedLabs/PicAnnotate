#ifndef MAKEIMAGESDIALOG_H
#define MAKEIMAGESDIALOG_H

#include "../ai/imagemaker.h"

#include <QDialog>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;

// AI > New Training Images: rare cases that nobody has photographed. Every image is looked
// at before it is kept, in a folder and a project of its own.
class MakeImagesDialog : public QDialog
{
    Q_OBJECT
public:
    explicit MakeImagesDialog(const Project &project, QWidget *parent = nullptr);

    ImageMaker::Setup setup() const;
    QVector<ImageMaker::Made> kept() const;

signals:
    void openRequested(const QString &projectFile);

protected:
    void reject() override;

private:
    QList<int> frames() const;
    void startOrStop();
    void add(const ImageMaker::Made &one);
    void save();
    void updateState();

    const Project &m_project;
    ImageMaker *m_maker;
    QVector<ImageMaker::Made> m_made;
    qint64 m_nextSeed = 1;          // goes on after saving: the same seed makes the same image
    QLineEdit *m_url;
    QComboBox *m_kind;
    QComboBox *m_where;
    QPlainTextEdit *m_prompts;
    QLineEdit *m_negative;
    QSpinBox *m_each;
    QDoubleSpinBox *m_strength;
    QSpinBox *m_steps;
    QDoubleSpinBox *m_guidance;
    QListWidget *m_list;
    QLabel *m_note;
    QProgressBar *m_bar;
    QPushButton *m_run;
    QPushButton *m_save;
};

#endif // MAKEIMAGESDIALOG_H
