#ifndef FIELDSPANEL_H
#define FIELDSPANEL_H

#include "../core/annoshape.h"
#include "../core/labelclass.h"

#include <QVariant>
#include <QWidget>

class QFormLayout;
class QLabel;

// The fields of the selected shapes' class, such as colour and "damaged", each with the
// widget that fits it. Hidden while the class has none. Like the other panels it changes
// nothing itself.
class FieldsPanel : public QWidget
{
    Q_OBJECT
public:
    explicit FieldsPanel(QWidget *parent = nullptr);

    // Shapes of one class, or none: then there is nothing to show.
    void setShapes(const LabelClass *label, const QVector<AnnoShape> &shapes);

signals:
    // An invalid value takes the field's value away.
    void valueChanged(const QString &field, const QVariant &value);

private:
    QWidget *editorFor(const ClassField &field);
    void fill(QWidget *editor, const ClassField &field, const QVector<AnnoShape> &shapes);

    QFormLayout *m_form;
    QLabel *m_title;
    QVector<ClassField> m_fields;
    QVector<QWidget *> m_editors;
    bool m_filling = false;
};

#endif // FIELDSPANEL_H
