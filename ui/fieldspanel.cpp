#include "fieldspanel.h"

#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>

#include <algorithm>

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
                emit valueChanged(name, box->currentData());
            else if (!m_filling && box->currentIndex() == 0)
                emit valueChanged(name, QVariant());
        });
        return box;
    }
    auto *edit = new QLineEdit(this);
    edit->setObjectName(QStringLiteral("field_") + name);
    if (field.kind == ClassField::Kind::Number)
        edit->setPlaceholderText(tr("a number"));
    connect(edit, &QLineEdit::editingFinished, this, [this, edit, field] {
        if (m_filling || !edit->isModified())
            return;
        edit->setModified(false);
        const QVariant value = field.accepted(edit->text());
        if (edit->text().trimmed().isEmpty()) {
            emit valueChanged(field.name, QVariant());
        } else if (value.isValid()) {
            emit valueChanged(field.name, value);
        } else {
            edit->setText(edit->property("before").toString());   // not a number
        }
    });
    return edit;
}

void FieldsPanel::setShapes(const LabelClass *label, const QVector<AnnoShape> &shapes)
{
    QVector<QVariantMap> values;
    for (const AnnoShape &shape : shapes)
        values.append(shape.attributes());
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
        // Somebody is writing in it: their text stays.
        if (edit->hasFocus() && edit->isModified())
            return;
        edit->setText(value.toString());
        edit->setProperty("before", edit->text());
    }
}
