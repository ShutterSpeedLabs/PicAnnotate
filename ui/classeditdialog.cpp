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
#include <QLabel>
#include <QLineEdit>
#include <QPixmap>
#include <QPushButton>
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

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_okButton = buttons->button(QDialogButtonBox::Ok);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(typesBox);
    layout->addWidget(hint);
    layout->addStretch();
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

    m_okButton->setEnabled(reason.isEmpty());
    m_okButton->setToolTip(reason);
}
