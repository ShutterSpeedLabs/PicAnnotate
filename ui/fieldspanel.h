#ifndef FIELDSPANEL_H
#define FIELDSPANEL_H

#include "../core/annoshape.h"
#include "../core/labelclass.h"

#include <QStringList>
#include <QVariant>
#include <QWidget>

#include <optional>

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

    // Shapes of one class on the image `frame`, or none: then there is nothing to show.
    void setShapes(const LabelClass *label, const QVector<AnnoShape> &shapes, int frame);
    // The same for things that are no shapes: what each has by the names of the fields.
    void setValues(const QVector<ClassField> &fields, const QVector<QVariantMap> &values, const QString &title);

    // What is still being typed counts as entered. For work that ends with a click on
    // something that takes no focus, such as a button of the toolbar.
    void commitPending();
    // Nothing that is still being typed is told any more: it belongs to another project.
    void clear();

signals:
    // An invalid value takes the field's value away.
    void valueChanged(const QString &field, const QVariant &value);
    // The same for shapes, by their ids: those it was entered for, which by now need not be
    // the selected ones, nor on the image that is shown.
    void shapeValueChanged(int frame, const QStringList &shapes, const QString &field, const QVariant &value);

private:
    struct Entered
    {
        int frame = -1;
        QStringList shapes;   // none: valueChanged()
        QString field;
        QVariant value;
    };

    QWidget *editorFor(const ClassField &field);
    // What was typed into this editor, if anything; it is not typed any more then.
    std::optional<Entered> takeTyped(QWidget *editor, const ClassField &field);
    void tell(const Entered &entered);
    void tellLate();
    void fill(QWidget *editor, const ClassField &field, const QVector<QVariantMap> &values);

    QFormLayout *m_form;
    QLabel *m_title;
    QVector<ClassField> m_fields;
    QVector<QWidget *> m_editors;
    bool m_filling = false;
    int m_frame = -1;
    QStringList m_shapes;       // the ids of those that are shown
    QVector<Entered> m_late;    // typed for shapes that are no longer shown, not told yet
};

#endif // FIELDSPANEL_H
