#ifndef TRAININGWORDSDIALOG_H
#define TRAININGWORDSDIALOG_H

#include "../core/labelschema.h"
#include "../core/questionwordings.h"

#include <QDialog>
#include <QMap>
#include <QSet>

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QTableWidget;

// What the classes are called in a training set for vision-language models, and
// how the questions made from boxes are worded. The class names in the project
// stay as they are.
class TrainingWordsDialog : public QDialog
{
    Q_OBJECT
public:
    // `used`: ids of the classes that have objects. The others are out of the way
    // until asked for, as datasets often declare many more than they use.
    TrainingWordsDialog(const LabelSchema &schema, const QuestionWordings &wordings, const QSet<int> &used,
                        QWidget *parent = nullptr);

    // By class id; every class is in it.
    QMap<int, ClassWords> classWords() const;
    const QuestionWordings &questionWordings() const { return m_wordings; }

    // "ped_occl_01" -> "ped occl", "TrafficLight" -> "traffic light".
    static QString readable(const QString &className);

    void accept() override;

private:
    void suggestNames();
    void showQuestion();
    bool keepQuestion();   // the text on show; false when it is not usable
    void showExample();

    LabelSchema m_schema;
    QuestionWordings m_wordings;

    QTableWidget *m_table;
    QCheckBox *m_showUnused;
    QComboBox *m_question;
    QComboBox *m_language;
    QPlainTextEdit *m_text;
    QLabel *m_example;
    int m_shownQuestion = 0;
    int m_shownLanguage = 0;
};

#endif // TRAININGWORDSDIALOG_H
