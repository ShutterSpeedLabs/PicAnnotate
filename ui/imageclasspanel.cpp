#include "imageclasspanel.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QVBoxLayout>

ImageClassPanel::ImageClassPanel(QWidget *parent)
    : QWidget(parent)
    , m_list(new QListWidget(this))
    , m_name(new QLineEdit(this))
    , m_add(new QPushButton(tr("Add"), this))
    , m_rename(new QPushButton(tr("Rename"), this))
    , m_color(new QPushButton(tr("Color"), this))
    , m_remove(new QPushButton(tr("Remove"), this))
    , m_onlyOne(new QCheckBox(tr("Only one class per image"), this))
    , m_hint(new QLabel(tr("Classes of the whole image, such as \"night\" or \"cat\"."), this))
{
    m_list->setMinimumHeight(60);
    m_list->setToolTip(tr("Tick the classes this image has. Alt+1 to Alt+9 tick the first nine."));
    m_name->setPlaceholderText(tr("New class for whole images"));
    m_onlyOne->setToolTip(tr("Ticking a class takes the other one off. This is what training a "
                             "classifier needs; leave it off for tags such as weather and time of "
                             "day."));
    m_hint->setWordWrap(true);
    m_hint->setStyleSheet(QStringLiteral("color: gray;"));

    auto *addRow = new QHBoxLayout;
    addRow->addWidget(m_name, 1);
    addRow->addWidget(m_add);
    auto *editRow = new QHBoxLayout;
    editRow->addWidget(m_rename);
    editRow->addWidget(m_color);
    editRow->addWidget(m_remove);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_hint);
    layout->addWidget(m_list, 1);
    layout->addWidget(m_onlyOne);
    layout->addLayout(addRow);
    layout->addLayout(editRow);

    connect(m_list, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
        if (m_updating)
            return;
        // Later, not now: the answer rebuilds the list, and this item with it,
        // while the list is still busy with the click.
        const int classId = item->data(Qt::UserRole).toInt();
        QMetaObject::invokeMethod(this, [this, classId] { emit classToggled(classId); },
                                  Qt::QueuedConnection);
    });
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
        for (QPushButton *button : {m_rename, m_color, m_remove})
            button->setEnabled(row >= 0);
    });
    connect(m_add, &QPushButton::clicked, this, &ImageClassPanel::addClass);
    connect(m_name, &QLineEdit::returnPressed, this, &ImageClassPanel::addClass);
    connect(m_rename, &QPushButton::clicked, this, &ImageClassPanel::renameClass);
    connect(m_color, &QPushButton::clicked, this, &ImageClassPanel::recolorClass);
    connect(m_remove, &QPushButton::clicked, this, &ImageClassPanel::removeClass);
    connect(m_onlyOne, &QCheckBox::toggled, this, [this](bool on) {
        if (m_updating)
            return;
        ImageClassSet edited = m_classes;
        edited.onlyOne = on;
        emit classesEdited(edited, -1, on ? tr("Allow one class per image")
                                          : tr("Allow several classes per image"));
    });
    setContents(false, ImageClassSet(), {});
}

void ImageClassPanel::setContents(bool available, const ImageClassSet &classes, const QVector<int> &chosen)
{
    setEnabled(available);
    m_classes = classes;
    const int row = m_list->currentRow();
    m_updating = true;
    m_list->clear();
    int n = 0;
    for (const LabelClass &one : classes.schema.classes()) {
        QPixmap swatch(12, 12);
        swatch.fill(one.color);
        auto *item = new QListWidgetItem(QIcon(swatch), one.name, m_list);
        item->setData(Qt::UserRole, one.id);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(chosen.contains(one.id) ? Qt::Checked : Qt::Unchecked);
        if (++n <= 9)
            item->setToolTip(tr("Alt+%1").arg(n));
    }
    m_onlyOne->setChecked(classes.onlyOne);
    m_updating = false;
    m_list->setCurrentRow(std::min(row, m_list->count() - 1));
    for (QPushButton *button : {m_rename, m_color, m_remove})
        button->setEnabled(m_list->currentRow() >= 0);
}

int ImageClassPanel::selectedClass() const
{
    const QListWidgetItem *item = m_list->currentItem();
    return item ? item->data(Qt::UserRole).toInt() : -1;
}

void ImageClassPanel::addClass()
{
    const QString name = m_name->text().simplified();
    if (name.isEmpty())
        return;
    if (m_classes.schema.findClassByName(name)) {
        QMessageBox::information(this, tr("Image Classes"), tr("There is a class \"%1\" already.").arg(name));
        return;
    }
    ImageClassSet edited = m_classes;
    edited.schema.ensureClass(name);
    m_name->clear();
    emit classesEdited(edited, -1, tr("Add image class"));
}

void ImageClassPanel::renameClass()
{
    const LabelClass *one = m_classes.schema.findClass(selectedClass());
    if (!one)
        return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Rename Image Class"), tr("Name:"),
                                               QLineEdit::Normal, one->name, &ok).simplified();
    if (!ok || name.isEmpty() || name == one->name)
        return;
    const LabelClass *other = m_classes.schema.findClassByName(name);
    if (other && other->id != one->id) {
        QMessageBox::information(this, tr("Image Classes"), tr("There is a class \"%1\" already.").arg(name));
        return;
    }
    ImageClassSet edited = m_classes;
    edited.schema.renameClass(one->id, name);
    emit classesEdited(edited, -1, tr("Rename image class"));
}

void ImageClassPanel::recolorClass()
{
    const LabelClass *one = m_classes.schema.findClass(selectedClass());
    if (!one)
        return;
    const QColor color = QColorDialog::getColor(one->color, this, tr("Color of %1").arg(one->name));
    if (!color.isValid())
        return;
    ImageClassSet edited = m_classes;
    edited.schema.setClassColor(one->id, color);
    emit classesEdited(edited, -1, tr("Change image class color"));
}

void ImageClassPanel::removeClass()
{
    const LabelClass *one = m_classes.schema.findClass(selectedClass());
    if (!one)
        return;
    const auto reply = QMessageBox::question(
        this, tr("Remove Image Class"),
        tr("Remove \"%1\" and take it off every image that has it? Undo brings it back.").arg(one->name),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (reply != QMessageBox::Yes)
        return;
    const int removed = one->id;
    ImageClassSet edited = m_classes;
    edited.schema.removeClass(removed);
    emit classesEdited(edited, removed, tr("Remove image class"));
}
