#include "labelpanel.h"

#include "classeditdialog.h"

#include <QHBoxLayout>
#include <QIcon>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPixmap>
#include <QPushButton>
#include <QVBoxLayout>

LabelPanel::LabelPanel(QWidget *parent)
    : QWidget(parent)
    , m_listWidget(new QListWidget(this))
    , m_editButton(new QPushButton("Edit Class", this))
    , m_removeButton(new QPushButton("Remove Class", this))
{
    auto *addButton = new QPushButton("Add Class", this);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_listWidget);
    // Side by side: the panels below need the height more.
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(addButton);
    buttons->addWidget(m_editButton);
    buttons->addWidget(m_removeButton);
    layout->addLayout(buttons);

    connect(addButton, &QPushButton::clicked, this, &LabelPanel::onAddClicked);
    connect(m_editButton, &QPushButton::clicked, this, &LabelPanel::onEditClicked);
    connect(m_removeButton, &QPushButton::clicked, this, &LabelPanel::onRemoveClicked);
    connect(m_listWidget, &QListWidget::currentRowChanged, this, &LabelPanel::onSelectionChanged);
    connect(m_listWidget, &QListWidget::itemDoubleClicked, this, &LabelPanel::onItemDoubleClicked);
    connect(m_listWidget, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
        if (m_refreshing || !item)
            return;
        const int id = item->data(Qt::UserRole).toInt();
        const bool hidden = item->checkState() == Qt::Unchecked;
        if (hidden == m_hiddenClassIds.contains(id))
            return;
        if (hidden)
            m_hiddenClassIds.insert(id);
        else
            m_hiddenClassIds.remove(id);
        emit hiddenClassesChanged(m_hiddenClassIds);
    });

    updateButtonState();
}

void LabelPanel::setLabelSchema(LabelSchema *schema)
{
    m_schema = schema;
    refresh();
}

void LabelPanel::refresh()
{
    // Rebuilding the list must not move the current class back to the first.
    const int currentId = currentLabelId();
    m_refreshing = true;
    m_listWidget->clear();
    if (!m_schema) {
        m_refreshing = false;
        updateButtonState();
        return;
    }

    QSet<int> stillThere;
    for (const LabelClass &label : m_schema->classes())
        stillThere.insert(label.id);
    m_hiddenClassIds.intersect(stillThere);

    // Kinds of a class stand below it, set in.
    for (int classId : m_schema->treeOrder()) {
        const LabelClass &label = *m_schema->findClass(classId);
        auto *item = new QListWidgetItem(QString(3 * m_schema->depthOf(classId), QLatin1Char(' ')) + label.name);
        item->setData(Qt::UserRole, label.id);

        // A swatch rather than coloured text: several of the generated class
        // colours are close to unreadable against the dark theme, and this shows
        // the colour the canvas actually draws with.
        QPixmap swatch(12, 12);
        swatch.fill(label.color);
        item->setIcon(QIcon(swatch));

        if (label.allowedTypes != AllShapeTypes) {
            QStringList allowed;
            for (ShapeType type : {ShapeType::Rect, ShapeType::Polygon, ShapeType::Polyline,
                                   ShapeType::Keypoint, ShapeType::Skeleton, ShapeType::Ellipse}) {
                if (label.allows(type))
                    allowed << shapeTypeToString(type);
            }
            item->setToolTip(tr("Can be drawn as: %1").arg(allowed.join(", ")));
        }

        // The checkbox shows or hides the class on the canvas.
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(m_hiddenClassIds.contains(label.id) ? Qt::Unchecked : Qt::Checked);

        m_listWidget->addItem(item);
    }
    m_refreshing = false;

    if (currentId >= 0)
        selectClass(currentId);
    if (m_listWidget->count() > 0 && m_listWidget->currentRow() < 0)
        m_listWidget->setCurrentRow(0);

    updateButtonState();
}

void LabelPanel::onAddClicked()
{
    if (!m_schema)
        return;

    ClassEditDialog dialog(m_schema, ClassEditDialog::Mode::Add, this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const int id = m_schema->addClass(dialog.className(), dialog.color(),
                                      dialog.allowedTypes(), dialog.keypointTemplateId());
    m_schema->setClassFields(id, dialog.fields());
    m_schema->setClassParent(id, dialog.parentClass());
    refresh();
    emit labelsChanged();
    selectClass(id);
}

void LabelPanel::onEditClicked()
{
    if (!m_schema || m_listWidget->currentRow() < 0)
        return;

    const int id = m_listWidget->currentItem()->data(Qt::UserRole).toInt();
    const LabelClass *existing = m_schema->findClass(id);
    if (!existing)
        return;

    ClassEditDialog dialog(m_schema, ClassEditDialog::Mode::Edit, this);
    dialog.setClass(existing->id, existing->name, existing->color,
                    existing->allowedTypes, existing->keypointTemplateId);
    dialog.setFields(existing->fields);
    dialog.setParentClass(existing->parentId);
    if (dialog.exec() != QDialog::Accepted)
        return;

    // Renaming or recolouring a class destroys no annotation data, so unlike
    // removal these go straight through the schema rather than onto the undo
    // stack — the same path addClass() has always taken. labelsChanged() is what
    // rebuilds the canvas and drops CLIP's cached text embeddings.
    m_schema->renameClass(id, dialog.className());
    m_schema->setClassColor(id, dialog.color());
    m_schema->setClassAllowedTypes(id, dialog.allowedTypes());
    m_schema->setClassKeypointTemplate(id, dialog.keypointTemplateId());
    m_schema->setClassFields(id, dialog.fields());
    m_schema->setClassParent(id, dialog.parentClass());

    refresh();
    emit labelsChanged();
    selectClass(id);
}

void LabelPanel::onRemoveClicked()
{
    if (!m_schema || m_listWidget->currentRow() < 0)
        return;

    emit removeClassRequested(m_listWidget->currentItem()->data(Qt::UserRole).toInt());
}

void LabelPanel::onSelectionChanged()
{
    updateButtonState();
    emit currentLabelChanged(currentLabelId());
}

void LabelPanel::onItemDoubleClicked(QListWidgetItem *item)
{
    if (!item)
        return;
    m_listWidget->setCurrentItem(item);
    onEditClicked();
}

void LabelPanel::selectClass(int id)
{
    for (int i = 0; i < m_listWidget->count(); ++i) {
        if (m_listWidget->item(i)->data(Qt::UserRole).toInt() == id) {
            m_listWidget->setCurrentRow(i);
            return;
        }
    }
}

void LabelPanel::updateButtonState()
{
    const bool haveSelection = m_schema && m_listWidget->currentRow() >= 0;
    m_editButton->setEnabled(haveSelection);
    m_removeButton->setEnabled(haveSelection);
}

int LabelPanel::currentLabelId() const
{
    if (!m_listWidget->currentItem())
        return -1;
    return m_listWidget->currentItem()->data(Qt::UserRole).toInt();
}
