#ifndef FIELDWALKBAR_H
#define FIELDWALKBAR_H

#include "../core/labelclass.h"

#include <QWidget>

class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPushButton;

// The strip above the image for filling in fields one after the other: which object, which
// field, and its answers with a number key for each. Keys work wherever the pointer is.
class FieldWalkBar : public QWidget
{
    Q_OBJECT
public:
    explicit FieldWalkBar(QWidget *parent = nullptr);

    void ask(const QString &object, const ClassField &field, const QVariant &now, int step, int steps);
    void end();

signals:
    void answered(const QVariant &value);
    void moved(int by);
    void closed();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void answer(int choice);

    ClassField m_field;
    QVector<QVariant> m_values;     // behind the number keys
    QLabel *m_text;
    QWidget *m_answers;
    QHBoxLayout *m_row;
    QLineEdit *m_edit;
    QPushButton *m_back;
    QPushButton *m_skip;
    QPushButton *m_close;
};

#endif // FIELDWALKBAR_H
