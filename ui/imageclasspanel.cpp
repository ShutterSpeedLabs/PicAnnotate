#include "imageclasspanel.h"

#include "fieldspanel.h"
#include "fieldtable.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QColorDialog>
#include <QCompleter>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QStringListModel>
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
    , m_tags(new QLineEdit(this))
    , m_knownTags(new QStringListModel(this))
    , m_fields(new FieldsPanel(this))
    , m_editFields(new QPushButton(tr("Fields of Images..."), this))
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
    auto *tagRow = new QHBoxLayout;
    tagRow->addWidget(new QLabel(tr("Tags:"), this));
    tagRow->addWidget(m_tags, 1);
    layout->addLayout(tagRow);
    layout->addWidget(m_fields);
    layout->addWidget(m_editFields);
    m_tags->setObjectName(QStringLiteral("imageTags"));
    m_tags->setPlaceholderText(tr("to sort by, with commas between"));
    m_tags->setToolTip(tr("Words of your own to find and sort images by, such as \"trip 3, check again\". They are no classes and "
                          "are not exported."));
    // The word after the last comma is what is being written.
    auto *completer = new QCompleter(m_knownTags, this);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setFilterMode(Qt::MatchContains);
    completer->setWidget(m_tags);
    connect(m_tags, &QLineEdit::textEdited, this, [this, completer](const QString &text) {
        const QString word = text.mid(text.lastIndexOf(QLatin1Char(',')) + 1).trimmed();
        completer->setCompletionPrefix(word);
        if (!word.isEmpty() && completer->completionCount() > 0)
            completer->complete();
        else
            completer->popup()->hide();
    });
    connect(completer, qOverload<const QString &>(&QCompleter::activated), this, [this](const QString &tag) {
        const qsizetype comma = m_tags->text().lastIndexOf(QLatin1Char(','));
        m_tags->setText((comma < 0 ? QString() : m_tags->text().left(comma + 1) + QLatin1Char(' ')) + tag);
        m_tags->setModified(true);
    });
    connect(m_tags, &QLineEdit::editingFinished, this, &ImageClassPanel::commitTags);
    m_editFields->setObjectName(QStringLiteral("editImageFields"));
    m_editFields->setToolTip(tr("What is said about every image besides its classes: a temperature, a place, yes or no"));
    connect(m_editFields, &QPushButton::clicked, this, &ImageClassPanel::editFields);
    connect(m_fields, &FieldsPanel::valueChanged, this,
            [this](const QString &field, const QVariant &value) { emit fieldEdited(m_index, field, value); });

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

void ImageClassPanel::commitTags()
{
    if (!m_tags->isModified())
        return;
    m_tags->setModified(false);
    emit tagsEdited(m_index, m_tags->text().split(QLatin1Char(','), Qt::SkipEmptyParts));
}

void ImageClassPanel::commitPending()
{
    commitTags();
    m_fields->commitPending();
}

void ImageClassPanel::clear()
{
    m_index = -1;
    m_tags->setModified(false);
    m_fields->clear();
}

void ImageClassPanel::setSorting(int index, const FrameAnnotations &frame, const QStringList &known)
{
    if (index != m_index) {
        commitPending();   // still told for m_index
        m_index = index;
    }
    if (m_knownTags->stringList() != known)
        m_knownTags->setStringList(known);
    // Somebody is writing in it: their text stays. Also without the focus, which it does not
    // have while another window is in front.
    if (!m_tags->isModified()) {
        m_tags->setText(frame.tags().join(QStringLiteral(", ")));
        m_tags->setModified(false);
    }
    m_fields->setValues(m_classes.fields, isEnabled() ? QVector<QVariantMap>{frame.fields()} : QVector<QVariantMap>(), tr("Fields of this image"));
}

void ImageClassPanel::editFields()
{
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Fields of Images"));
    auto *table = new FieldTable(false, &dialog);
    table->setFields(m_classes.fields);
    auto *hint = new QLabel(tr("What is said about every image, such as temperature (a number) or place (a text)."), &dialog);
    auto *problem = new QLabel(&dialog);
    problem->setStyleSheet(QStringLiteral("color: #f0b95a;"));
    problem->setWordWrap(true);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(hint);
    layout->addWidget(table, 1);
    layout->addWidget(problem);
    layout->addWidget(buttons);
    connect(table, &FieldTable::changed, &dialog, [table, problem, buttons] {
        problem->setText(table->problem());
        buttons->button(QDialogButtonBox::Ok)->setEnabled(table->problem().isEmpty());
    });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted || table->fields() == m_classes.fields)
        return;
    ImageClassSet edited = m_classes;
    edited.fields = table->fields();
    emit classesEdited(edited, -1, tr("Change the fields of images"));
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
