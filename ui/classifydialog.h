#ifndef CLASSIFYDIALOG_H
#define CLASSIFYDIALOG_H

#include "../ai/imageclassifier.h"

#include <QDialog>
#include <QHash>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QTableWidget;

// AI > Classes of Images: a model of one's own says what class each image is. Nothing is
// taken over until the user has seen how many images each class would get.
class ClassifyDialog : public QDialog
{
    Q_OBJECT
public:
    enum Where { WithoutClass, AllImages, ThisImage };
    ClassifyDialog(const Project &project, QWidget *parent = nullptr);

    Where where() const;
    void setAnswers(const QVector<ImageClassRun::Answer> &answers);
    void setNote(const QString &text);
    // What the images would get with the sureness that is set: names of classes by frame.
    QHash<int, QStringList> chosen() const;

signals:
    void runRequested();
    void lookRequested(const QVector<int> &frames, const QString &title, const QHash<int, QString> &notes);
    void takeRequested(const QHash<int, QStringList> &classes);

private:
    void fill();

    const Project &m_project;
    QVector<ImageClassRun::Answer> m_answers;
    QComboBox *m_where;
    QDoubleSpinBox *m_sure;
    QPushButton *m_run;
    QTableWidget *m_table;
    QPushButton *m_take;
    QLabel *m_note;
};

#endif // CLASSIFYDIALOG_H
