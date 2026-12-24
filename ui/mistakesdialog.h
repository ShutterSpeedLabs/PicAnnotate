#ifndef MISTAKESDIALOG_H
#define MISTAKESDIALOG_H

#include "../ai/labelcomparison.h"
#include "../ai/labelmistakes.h"

#include <QDialog>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QPushButton;

// AI > Find Label Mistakes: where a model disagrees with the labels, the likeliest
// mistakes first. Stays open beside the main window: a click goes to the image, and one
// button puts the label right as the model sees it.
class MistakesDialog : public QDialog
{
    Q_OBJECT
public:
    explicit MistakesDialog(const Project &project, QWidget *parent = nullptr);

    LabelMistakeRun::Settings settings() const;

    // Leaves out what is in `right`: places that somebody looked at and found right.
    void setMistakes(const QVector<LabelMistake> &mistakes, const QSet<QString> &right);
    void setNote(const QString &text);
    // Shows where another set of labels differs instead, with how far the two agree.
    void setComparison(const LabelComparison::Result &result, const QString &name);
    bool comparesLabels() const { return m_comparing; }
    int count() const { return int(m_mistakes.size()); }

    // The one that is shown, or nothing.
    const LabelMistake *current() const;
    // Off the list, and on to the next.
    void removeCurrent();
    // All that are listed now.
    void removeListed();

    static QString describe(const LabelMistake &mistake, const Project &project);
    static QString summaryOf(const LabelComparison::Result &result);

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

signals:
    void lookRequested();
    void mistakeSelected(const LabelMistake &mistake);
    // As the model sees it: a label is added, changed or taken away.
    void takeRequested(const LabelMistake &mistake);
    void rightRequested(const LabelMistake &mistake);
    // All that are listed.
    void takeAllRequested(const QVector<LabelMistake> &mistakes);

private:
    void fill();
    void refresh();

    const Project &m_project;
    QVector<LabelMistake> m_mistakes;
    int m_rightOnes = 0;
    bool m_looked = false;
    bool m_comparing = false;
    bool m_placed = false;

    QLabel *m_intro;
    QWidget *m_how;
    QPushButton *m_takeAll;
    QComboBox *m_by;   // which model looks
    QDoubleSpinBox *m_sure;
    QLabel *m_note;
    QComboBox *m_kinds;
    QListWidget *m_list;
    QLabel *m_about;
    QPushButton *m_take;
    QPushButton *m_right;
};

#endif // MISTAKESDIALOG_H
