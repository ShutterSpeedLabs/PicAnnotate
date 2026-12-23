#include "classeditdialog.h"

#include "../core/keypointtemplate.h"
#include "../core/labelschema.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPixmap>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {

// Declaration order matches ShapeType, so a checkbox index is a ShapeType.
struct TypeEntry
{
    ShapeType type;
    ShapeTypeFlag flag;
    const char *label;
};

const TypeEntry kTypeEntries[] = {
    {ShapeType::Rect,     RectShapeFlag,     "Box"},
    {ShapeType::Polygon,  PolygonShapeFlag,  "Polygon"},
    {ShapeType::Polyline, PolylineShapeFlag, "Polyline"},
    {ShapeType::Keypoint, KeypointShapeFlag, "Keypoint"},
    {ShapeType::Skeleton, SkeletonShapeFlag, "Skeleton"},
};

constexpr int kTypeCount = int(sizeof(kTypeEntries) / sizeof(kTypeEntries[0]));

} // namespace

ClassEditDialog::ClassEditDialog(const LabelSchema *schema, Mode mode, QWidget *parent)
    : QDialog(parent)
    , m_schema(schema)
    , m_nameEdit(new QLineEdit(this))
    , m_colorButton(new QPushButton(this))
    , m_templateCombo(new QComboBox(this))
    , m_fields(new QTableWidget(0, 4, this))
    , m_reason(new QLabel(this))
{
    setWindowTitle(mode == Mode::Add ? tr("Add Class") : tr("Edit Class"));

    auto *form = new QFormLayout;
    form->addRow(tr("Name:"), m_nameEdit);
    form->addRow(tr("Colour:"), m_colorButton);

    // --- allowed geometries --------------------------------------------------
    auto *typesBox = new QGroupBox(tr("Can be drawn as"), this);
    auto *typesGrid = new QGridLayout(typesBox);
    for (int i = 0; i < kTypeCount; ++i) {
        auto *check = new QCheckBox(tr(kTypeEntries[i].label), typesBox);
        check->setChecked(true);
        connect(check, &QCheckBox::toggled, this, &ClassEditDialog::onAllowedTypesChanged);
        m_typeChecks.append(check);
        typesGrid->addWidget(check, i / 2, i % 2);
    }

    // --- keypoint template ---------------------------------------------------
    m_templateCombo->addItem(tr("COCO-17 (default)"), QString());
    if (m_schema) {
        for (const KeypointTemplate &tmpl : m_schema->keypointTemplates()) {
            if (tmpl.id == KeypointTemplate::coco17Id())
                continue;   // already the default entry
            m_templateCombo->addItem(
                tr("%1 (%2 points)").arg(tmpl.name.isEmpty() ? tmpl.id : tmpl.name)
                    .arg(tmpl.pointCount()),
                tmpl.id);
        }
    }
    form->addRow(tr("Skeleton template:"), m_templateCombo);

    auto *hint = new QLabel(
        tr("The template decides how many named points a skeleton of this class "
           "starts with, and the order they are exported in."),
        this);
    hint->setWordWrap(true);
    QFont hintFont = hint->font();
    hintFont.setPointSizeF(hintFont.pointSizeF() * 0.9);
    hint->setFont(hintFont);

    // --- fields ----------------------------------------------------------------
    auto *fieldsBox = new QGroupBox(tr("Fields: what is said about every object"), this);
    m_fields->setObjectName(QStringLiteral("classFields"));
    m_fields->setHorizontalHeaderLabels({tr("Name"), tr("Kind"), tr("Choices"), tr("Changes")});
    m_fields->horizontalHeaderItem(2)->setToolTip(tr("With commas between, such as: red, blue, white"));
    m_fields->horizontalHeaderItem(3)->setToolTip(tr("In a video it may change on one object, such as \"braking\". What does not "
                                                     "change is said once for the whole track."));
    m_fields->verticalHeader()->hide();
    m_fields->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_fields->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_fields->setSelectionMode(QAbstractItemView::SingleSelection);
    m_fields->setMinimumHeight(110);
    m_fields->setMinimumWidth(440);
    m_fields->setColumnWidth(0, 110);
    m_fields->setColumnWidth(1, 105);
    m_fields->setColumnWidth(3, 75);
    m_fields->verticalHeader()->setDefaultSectionSize(30);
    auto *addField = new QPushButton(tr("Add Field"), fieldsBox);
    auto *removeField = new QPushButton(tr("Remove Field"), fieldsBox);
    addField->setObjectName(QStringLiteral("addField"));
    addField->setAutoDefault(false);
    removeField->setAutoDefault(false);
    removeField->setToolTip(tr("Values that shapes have already stay in the project."));
    auto *fieldButtons = new QHBoxLayout;
    fieldButtons->addWidget(addField);
    fieldButtons->addWidget(removeField);
    fieldButtons->addStretch();
    auto *fieldsLayout = new QVBoxLayout(fieldsBox);
    fieldsLayout->addWidget(m_fields);
    fieldsLayout->addLayout(fieldButtons);
    connect(addField, &QPushButton::clicked, this, [this] {
        addFieldRow(ClassField(), false);
        m_fields->editItem(m_fields->item(m_fields->rowCount() - 1, 0));
        updateOkEnabled();
    });
    connect(removeField, &QPushButton::clicked, this, [this] {
        m_fields->removeRow(m_fields->currentRow());
        updateOkEnabled();
    });
    connect(m_fields, &QTableWidget::itemChanged, this, [this] { updateOkEnabled(); });

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_okButton = buttons->button(QDialogButtonBox::Ok);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(typesBox);
    layout->addWidget(hint);
    layout->addWidget(fieldsBox, 1);
    m_reason->setWordWrap(true);
    m_reason->setStyleSheet(QStringLiteral("color: #f0b95a;"));
    layout->addWidget(m_reason);
    layout->addWidget(buttons);

    connect(m_colorButton, &QPushButton::clicked, this, &ClassEditDialog::onPickColor);
    connect(m_nameEdit, &QLineEdit::textChanged, this, [this] { updateOkEnabled(); });

    // A colour is always suggested rather than left unset, so classes stay
    // visually consistent however they were created.
    const int nextIndex = m_schema ? m_schema->classes().size() : 0;
    m_color = LabelSchema::suggestedColorForIndex(nextIndex);
    updateColorButton();

    onAllowedTypesChanged();
    updateOkEnabled();
    m_nameEdit->setFocus();
}

void ClassEditDialog::setClass(int id, const QString &name, const QColor &color,
                              ShapeTypeFlags allowedTypes, const QString &keypointTemplateId)
{
    m_editingId = id;
    m_nameEdit->setText(name);

    if (color.isValid()) {
        m_color = color;
        updateColorButton();
    }

    for (int i = 0; i < kTypeCount && i < m_typeChecks.size(); ++i)
        m_typeChecks.at(i)->setChecked(allowedTypes.testFlag(kTypeEntries[i].flag));

    const int templateIndex = m_templateCombo->findData(keypointTemplateId);
    m_templateCombo->setCurrentIndex(templateIndex >= 0 ? templateIndex : 0);

    onAllowedTypesChanged();
    updateOkEnabled();
    m_nameEdit->selectAll();
}

QString ClassEditDialog::className() const
{
    return m_nameEdit->text().trimmed();
}

ShapeTypeFlags ClassEditDialog::allowedTypes() const
{
    ShapeTypeFlags flags = NoShapeTypes;
    for (int i = 0; i < kTypeCount && i < m_typeChecks.size(); ++i) {
        if (m_typeChecks.at(i)->isChecked())
            flags |= kTypeEntries[i].flag;
    }
    return flags;
}

QString ClassEditDialog::keypointTemplateId() const
{
    return m_templateCombo->currentData().toString();
}

void ClassEditDialog::addFieldRow(const ClassField &field, bool existing)
{
    const QSignalBlocker blocker(m_fields);
    const int row = m_fields->rowCount();
    m_fields->insertRow(row);
    auto *name = new QTableWidgetItem(field.name);
    if (existing) {
        // Shapes have values under this name.
        name->setFlags(name->flags() & ~Qt::ItemIsEditable);
        name->setToolTip(tr("The name of a field stays. Add another field for another name."));
    }
    m_fields->setItem(row, 0, name);
    auto *kind = new QComboBox(m_fields);
    kind->addItem(tr("Choice"), int(ClassField::Kind::Choice));
    kind->addItem(tr("Yes or no"), int(ClassField::Kind::YesNo));
    kind->addItem(tr("Number"), int(ClassField::Kind::Number));
    kind->addItem(tr("Text"), int(ClassField::Kind::Text));
    kind->setCurrentIndex(kind->findData(int(field.kind)));
    m_fields->setCellWidget(row, 1, kind);
    auto *choices = new QTableWidgetItem(field.choices.join(QStringLiteral(", ")));
    m_fields->setItem(row, 2, choices);
    auto *changes = new QTableWidgetItem;
    changes->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
    changes->setCheckState(field.mayChange ? Qt::Checked : Qt::Unchecked);
    m_fields->setItem(row, 3, changes);
    const auto showKind = [this, kind, choices] {
        const QSignalBlocker quiet(m_fields);
        const bool isChoice = kind->currentData().toInt() == int(ClassField::Kind::Choice);
        choices->setFlags(isChoice ? Qt::ItemIsEnabled | Qt::ItemIsEditable | Qt::ItemIsSelectable : Qt::ItemIsSelectable);
    };
    showKind();
    connect(kind, &QComboBox::currentIndexChanged, this, [this, showKind] {
        showKind();
        updateOkEnabled();
    });
}

void ClassEditDialog::setFields(const QVector<ClassField> &fields)
{
    m_fields->setRowCount(0);
    for (const ClassField &field : fields)
        addFieldRow(field, true);
    updateOkEnabled();
}

QVector<ClassField> ClassEditDialog::fields() const
{
    QVector<ClassField> fields;
    for (int row = 0; row < m_fields->rowCount(); ++row) {
        ClassField field;
        field.name = m_fields->item(row, 0)->text().simplified();
        field.kind = ClassField::Kind(qobject_cast<QComboBox *>(m_fields->cellWidget(row, 1))->currentData().toInt());
        if (field.kind == ClassField::Kind::Choice) {
            for (const QString &choice : m_fields->item(row, 2)->text().split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                if (!choice.simplified().isEmpty() && !field.choices.contains(choice.simplified(), Qt::CaseInsensitive))
                    field.choices.append(choice.simplified());
            }
        }
        field.mayChange = m_fields->item(row, 3)->checkState() == Qt::Checked;
        fields.append(field);
    }
    return fields;
}

void ClassEditDialog::onPickColor()
{
    const QColor picked = QColorDialog::getColor(m_color, this, tr("Class Colour"));
    if (!picked.isValid())
        return;
    m_color = picked;
    updateColorButton();
}

void ClassEditDialog::onAllowedTypesChanged()
{
    // The template only has any effect on a skeleton, so hide the fact that it
    // is being stored when the class cannot be drawn as one.
    const bool skeletonAllowed = allowedTypes().testFlag(SkeletonShapeFlag);
    m_templateCombo->setEnabled(skeletonAllowed);
    updateOkEnabled();
}

void ClassEditDialog::updateColorButton()
{
    QPixmap swatch(48, 16);
    swatch.fill(m_color);
    m_colorButton->setIcon(QIcon(swatch));
    m_colorButton->setText(m_color.name(QColor::HexRgb));
}

void ClassEditDialog::updateOkEnabled()
{
    if (!m_okButton)
        return;

    const QString name = className();
    QString reason;

    if (name.isEmpty()) {
        reason = tr("Enter a class name.");
    } else if (allowedTypes() == NoShapeTypes) {
        // A class that permits no geometry could never be drawn with, so it is
        // rejected here rather than becoming a label nothing can use.
        reason = tr("Allow at least one geometry.");
    } else if (m_schema) {
        const LabelClass *existing = m_schema->findClassByName(name);
        if (existing && existing->id != m_editingId)
            reason = tr("A class named \"%1\" already exists.").arg(name);
    }
    QStringList names;
    for (const ClassField &field : fields()) {
        if (!reason.isEmpty())
            break;
        if (field.name.isEmpty())
            reason = tr("A field has no name yet.");
        else if (!ClassField::isGoodName(field.name))
            reason = tr("A field cannot be called \"%1\": shapes use that name for something else.").arg(field.name);
        else if (names.contains(field.name, Qt::CaseInsensitive))
            reason = tr("There are two fields called \"%1\".").arg(field.name);
        else if (field.kind == ClassField::Kind::Choice && field.choices.size() < 2)
            reason = tr("Write at least two choices for \"%1\", with a comma between.").arg(field.name);
        names.append(field.name);
    }

    m_reason->setText(reason);
    m_reason->setVisible(!reason.isEmpty() && !name.isEmpty());   // an empty form needs no reproach
    m_okButton->setEnabled(reason.isEmpty());
    m_okButton->setToolTip(reason);
}
