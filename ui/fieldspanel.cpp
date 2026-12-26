#include "fieldspanel.h"

#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QTimer>

#include <algorithm>
#include <utility>

FieldsPanel::FieldsPanel(QWidget *parent)
    : QWidget(parent)
    , m_form(new QFormLayout(this))
    , m_title(new QLabel(this))
{
    setObjectName(QStringLiteral("fieldsPanel"));
    m_form->setContentsMargins(2, 2, 2, 4);
    m_form->setVerticalSpacing(4);
    m_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    m_form->addRow(m_title);
    hide();
}

QWidget *FieldsPanel::editorFor(const ClassField &field)
{
    const QString name = field.name;
    if (field.kind == ClassField::Kind::YesNo || field.kind == ClassField::Kind::Choice) {
        auto *box = new QComboBox(this);
        box->addItem(QStringLiteral("–"), QVariant());
        if (field.kind == ClassField::Kind::YesNo) {
            box->addItem(tr("Yes"), true);
            box->addItem(tr("No"), false);
        } else {
            for (const QString &choice : field.choices)
                box->addItem(choice, choice);
        }
        box->setObjectName(QStringLiteral("field_") + name);
        connect(box, &QComboBox::activated, this, [this, box, name] {
            if (!m_filling && !box->currentData().isNull())
                tell({m_frame, m_shapes, name, box->currentData()});
            else if (!m_filling && box->currentIndex() == 0)
                tell({m_frame, m_shapes, name, QVariant()});
        });
        return box;
    }
    auto *edit = new QLineEdit(this);
    edit->setObjectName(QStringLiteral("field_") + name);
    if (field.kind == ClassField::Kind::Number)
        edit->setPlaceholderText(tr("a number"));
    connect(edit, &QLineEdit::editingFinished, this, [this, edit, field] {
        if (m_filling)
            return;
        if (const std::optional<Entered> typed = takeTyped(edit, field))
            tell(*typed);
    });
    return edit;
}

std::optional<FieldsPanel::Entered> FieldsPanel::takeTyped(QWidget *editor, const ClassField &field)
{
    auto *edit = qobject_cast<QLineEdit *>(editor);
    if (!edit || !edit->isModified())
        return std::nullopt;
    edit->setModified(false);
    const bool emptied = edit->text().trimmed().isEmpty();
    const QVariant value = emptied ? QVariant() : field.accepted(edit->text());
    if (!emptied && !value.isValid()) {
        edit->setText(edit->property("before").toString());   // not a number
        return std::nullopt;
    }
    return Entered{m_frame, m_shapes, field.name, value};
}

void FieldsPanel::tell(const Entered &entered)
{
    if (entered.shapes.isEmpty())
        emit valueChanged(entered.field, entered.value);
    else
        emit shapeValueChanged(entered.frame, entered.shapes, entered.field, entered.value);
}

void FieldsPanel::tellLate()
{
    const QVector<Entered> late = std::exchange(m_late, {});
    for (const Entered &entered : late)
        tell(entered);
}

void FieldsPanel::commitPending()
{
    tellLate();
    // All of them are taken first: what is told can change the editors.
    QVector<Entered> typed;
    for (int i = 0; i < m_fields.size(); ++i) {
        if (const std::optional<Entered> one = takeTyped(m_editors.at(i), m_fields.at(i)))
            typed.append(*one);
    }
    for (const Entered &entered : std::as_const(typed))
        tell(entered);
}

void FieldsPanel::clear()
{
    m_late.clear();
    m_frame = -1;
    m_shapes.clear();
    for (QWidget *editor : std::as_const(m_editors)) {
        if (auto *edit = qobject_cast<QLineEdit *>(editor))
            edit->setModified(false);
    }
}

void FieldsPanel::setShapes(const LabelClass *label, const QVector<AnnoShape> &shapes, int frame)
{
    QVector<QVariantMap> values;
    QStringList ids;
    for (const AnnoShape &shape : shapes) {
        values.append(shape.attributes());
        ids.append(shape.id());
    }
    if (frame != m_frame || ids != m_shapes) {
        for (int i = 0; i < m_fields.size(); ++i) {
            if (const std::optional<Entered> typed = takeTyped(m_editors.at(i), m_fields.at(i)))
                m_late.append(*typed);
        }
        // Told a moment later: the selection changes in the middle of an edit or an undo as
        // well, and there is no place for another edit then.
        if (!m_late.isEmpty())
            QTimer::singleShot(0, this, &FieldsPanel::tellLate);
        m_frame = frame;
        m_shapes = ids;
    }
    setValues(label ? label->fields : QVector<ClassField>(), values,
              !label ? QString()
              : shapes.size() == 1 ? tr("Fields of this %1").arg(label->name)
                                   : tr("Fields of %1 shapes: %2").arg(shapes.size()).arg(label->name));
}

void FieldsPanel::setValues(const QVector<ClassField> &fields, const QVector<QVariantMap> &values, const QString &title)
{
    if (values.isEmpty() || fields.isEmpty()) {
        // Only out of sight: every edit takes the selection away for a moment.
        hide();
        return;
    }
    m_filling = true;
    if (fields != m_fields) {
        // Not deleted at once, as removeRow() does it: the editor whose value was just
        // changed is still telling so, and the change can bring us here.
        while (m_form->rowCount() > 1) {
            const QFormLayout::TakeRowResult row = m_form->takeRow(1);
            for (QLayoutItem *item : {row.labelItem, row.fieldItem}) {
                if (item && item->widget()) {
                    item->widget()->hide();
                    item->widget()->setObjectName(QString());   // its successor has the name now
                    item->widget()->deleteLater();
                }
                delete item;
            }
        }
        m_editors.clear();
        m_fields = fields;
        for (const ClassField &field : fields) {
            m_editors.append(editorFor(field));
            m_form->addRow(field.name + QLatin1Char(':'), m_editors.last());
        }
    }
    for (int i = 0; i < m_fields.size(); ++i) {
        fill(m_editors.at(i), m_fields.at(i), values);
        // Asked for only where it applies, unless there is a value that would be hidden.
        const bool asked = std::any_of(values.begin(), values.end(), [&](const QVariantMap &one) {
            return m_fields.at(i).applies(one) || one.contains(m_fields.at(i).name);
        });
        m_form->setRowVisible(m_editors.at(i), asked);
    }
    m_filling = false;
    m_title->setText(title);
    show();
}

void FieldsPanel::fill(QWidget *editor, const ClassField &field, const QVector<QVariantMap> &values)
{
    // What they have in common; nothing when they differ.
    QVariant value = field.accepted(values.first().value(field.name));
    bool differ = false;
    for (const QVariantMap &one : values)
        differ = differ || field.accepted(one.value(field.name)) != value;
    if (differ)
        value = QVariant();
    editor->setToolTip(differ ? tr("The selected shapes have different values.") : QString());
    if (auto *box = qobject_cast<QComboBox *>(editor)) {
        const int index = value.isValid() ? box->findData(value) : 0;
        box->setItemText(0, differ ? tr("(different)") : QStringLiteral("–"));
        box->setCurrentIndex(std::max(0, index));
    } else if (auto *edit = qobject_cast<QLineEdit *>(editor)) {
        // Somebody is writing in it: their text stays. Also without the focus, which it does
        // not have while another window is in front.
        if (edit->isModified())
            return;
        edit->setText(value.toString());
        edit->setProperty("before", edit->text());
    }
}
