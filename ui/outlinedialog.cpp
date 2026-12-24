#include "outlinedialog.h"

#include "../ai/modelmanager.h"
#include "../core/project.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>

namespace {

int boxCount(const QMap<int, QStringList> &boxes)
{
    int count = 0;
    for (const QStringList &ids : boxes)
        count += int(ids.size());
    return count;
}

} // namespace

OutlineDialog::OutlineDialog(const Project &project, const QStringList &selectedIds, QWidget *parent)
    : QDialog(parent)
    , m_project(project)
    , m_selected(selectedIds)
    , m_theSelected(new QRadioButton(this))
    , m_thisImage(new QRadioButton(this))
    , m_allImages(new QRadioButton(this))
    , m_class(new QComboBox(this))
{
    setWindowTitle(tr("Boxes to Outlines"));
    const ModelSpec *model = ModelManager::instance().selectedModel(ModelTask::SamEncoder);
    auto *intro = new QLabel(
        tr("SAM looks at what is in each box and traces its outline. The class, texts and attributes stay. A box stays "
           "a box where no outline fits it, and so do locked boxes and those of tracks.\n\nModel: %1")
            .arg(model ? model->displayName.section(QStringLiteral(" — "), 0, 0) : tr("none")),
        this);
    intro->setWordWrap(true);
    m_class->addItem(tr("All classes"), -1);
    for (const LabelClass &label : project.labelSchema().classes()) {
        if (label.allows(ShapeType::Polygon))
            m_class->addItem(label.name, label.id);
    }
    auto *form = new QFormLayout;
    form->addRow(tr("Class:"), m_class);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_start = buttons->addButton(tr("Make Outlines"), QDialogButtonBox::AcceptRole);
    m_start->setDefault(true);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addWidget(m_theSelected);
    layout->addWidget(m_thisImage);
    layout->addWidget(m_allImages);
    layout->addLayout(form);
    layout->addWidget(buttons);
    setMinimumWidth(420);

    m_theSelected->setObjectName(QStringLiteral("outlineSelected"));
    m_thisImage->setObjectName(QStringLiteral("outlineThisImage"));
    m_allImages->setObjectName(QStringLiteral("outlineAllImages"));
    m_class->setObjectName(QStringLiteral("outlineClass"));
    (m_selected.isEmpty() ? m_thisImage : m_theSelected)->setChecked(true);
    m_theSelected->setVisible(!m_selected.isEmpty());

    connect(m_class, &QComboBox::currentIndexChanged, this, &OutlineDialog::refresh);
    for (QRadioButton *button : {m_theSelected, m_thisImage, m_allImages})
        connect(button, &QRadioButton::toggled, this, &OutlineDialog::refresh);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    refresh();
    // Nothing on this image, but on others.
    if (m_selected.isEmpty() && !m_start->isEnabled())
        m_allImages->setChecked(true);
}

OutlineRun::Selection OutlineDialog::selection() const
{
    OutlineRun::Selection selection;
    if (m_allImages->isChecked())
        selection.frames = m_project.storedFrames().keys();
    else
        selection.frames = {m_project.currentIndex()};
    if (m_theSelected->isChecked())
        selection.ids = m_selected;
    else if (m_class->currentData().toInt() >= 0)
        selection.classes = {m_class->currentData().toInt()};
    return selection;
}

void OutlineDialog::refresh()
{
    OutlineRun::Selection here;
    here.frames = {m_project.currentIndex()};
    if (m_class->currentData().toInt() >= 0)
        here.classes = {m_class->currentData().toInt()};
    OutlineRun::Selection everywhere = here;
    everywhere.frames = m_project.storedFrames().keys();
    OutlineRun::Selection chosen{{m_project.currentIndex()}, {}, m_selected};
    const auto all = OutlineRun::boxesFor(m_project, everywhere);
    const int selected = m_selected.isEmpty() ? 0 : boxCount(OutlineRun::boxesFor(m_project, chosen));
    m_theSelected->setText(selected == 1 ? tr("The selected box") : tr("The %1 selected boxes").arg(selected));
    m_thisImage->setText(tr("This image: %1 boxes").arg(all.value(m_project.currentIndex()).size()));
    m_allImages->setText(tr("All images: %1 boxes on %2 images").arg(boxCount(all)).arg(all.size()));
    m_class->setEnabled(!m_theSelected->isChecked());
    m_start->setEnabled(boxCount(OutlineRun::boxesFor(m_project, selection())) > 0);
}
