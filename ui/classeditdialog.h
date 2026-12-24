#ifndef CLASSEDITDIALOG_H
#define CLASSEDITDIALOG_H

#include <QColor>
#include <QDialog>

#include "../core/labelclass.h"

class LabelSchema;

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLineEdit;
class QPushButton;
class QLabel;
class FieldTable;

// Creates or edits one LabelClass.
//
// LabelClass has carried `allowedTypes` and `keypointTemplateId` since it was
// written — both are serialised and both are honoured when drawing and
// exporting — but nothing ever offered a way to set them, so every class was
// created permissive and untemplated. This dialog is that way.
class ClassEditDialog : public QDialog
{
    Q_OBJECT
public:
    enum class Mode { Add, Edit };

    // `schema` supplies the keypoint template choices and is used to reject a
    // name that would collide with another class. Never modified here: the
    // caller applies the result, so a rejected dialog leaves nothing behind.
    ClassEditDialog(const LabelSchema *schema, Mode mode, QWidget *parent = nullptr);

    // Pre-fills the fields for an existing class. `id` is excluded from the
    // name-collision check, so re-saving without renaming is allowed.
    void setClass(int id, const QString &name, const QColor &color,
                  ShapeTypeFlags allowedTypes, const QString &keypointTemplateId);

    QString className() const;
    QColor color() const { return m_color; }
    // For classes of sounds, which have no shape.
    void hideShapes();
    ShapeTypeFlags allowedTypes() const;
    QString keypointTemplateId() const;

    // The class it is a kind of, or -1.
    void setParentClass(int id);
    int parentClass() const;

    // What is said about every object of the class.
    void setFields(const QVector<ClassField> &fields);
    QVector<ClassField> fields() const;

private slots:
    void onPickColor();
    void onAllowedTypesChanged();

private:
    void updateColorButton();
    void updateOkEnabled();

    const LabelSchema *m_schema = nullptr;
    int m_editingId = -1;

    QLineEdit *m_nameEdit;
    QPushButton *m_colorButton;
    QComboBox *m_templateCombo;
    QFormLayout *m_form = nullptr;
    QComboBox *m_parent;
    QPushButton *m_okButton = nullptr;
    FieldTable *m_fields;
    QLabel *m_reason;      // why it cannot be accepted yet

    // Index order matches ShapeType, so the checkbox list and the flag list stay
    // in step without a second mapping to keep correct.
    QVector<QCheckBox *> m_typeChecks;

    QColor m_color;
};

#endif // CLASSEDITDIALOG_H
