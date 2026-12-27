#include "layoutsdialog.h"

#include "filechooser.h"
#include "../core/naturalorder.h"
#include "../io/formatregistry.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QStandardPaths>
#include <QVBoxLayout>

#include <algorithm>

LayoutsDialog::LayoutsDialog(QWidget *parent)
    : QDialog(parent)
    , m_list(new QListWidget(this))
    , m_about(new QLabel)
    , m_rename(new QPushButton(tr("Rename..."), this))
    , m_remove(new QPushButton(tr("Delete..."), this))
    , m_save(new QPushButton(tr("Save as File..."), this))
    , m_atOnce(new QCheckBox(tr("Open such a folder at once when nothing in it is new"), this))
{
    setWindowTitle(tr("Dataset Configurations"));
    auto *text = new QLabel(tr("How folders are read that do not say it themselves. PicAnnotate offers to remember one when you open such a folder, "
                               "and uses it by itself for folders that are laid out alike."), this);
    text->setWordWrap(true);
    m_about->setWordWrap(true);
    m_about->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_about->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_about->setTextFormat(Qt::PlainText);
    m_about->setMargin(6);
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setWidget(m_about);

    auto *open = new QPushButton(tr("Load File..."), this);
    auto *middle = new QHBoxLayout;
    middle->addWidget(m_list, 2);
    middle->addWidget(scroll, 3);
    auto *buttons = new QHBoxLayout;
    for (QPushButton *button : {m_rename, m_remove, m_save, open}) {
        button->setAutoDefault(false);
        buttons->addWidget(button);
    }
    buttons->addStretch(1);
    auto *box = new QDialogButtonBox(QDialogButtonBox::Close, this);
    buttons->addWidget(box);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(text);
    layout->addLayout(middle, 1);
    layout->addWidget(m_atOnce);
    layout->addLayout(buttons);
    resize(720, 420);

    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_list, &QListWidget::currentRowChanged, this, [this] { showCurrent(); });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this] { rename(); });
    connect(m_rename, &QPushButton::clicked, this, [this] { rename(); });
    connect(m_remove, &QPushButton::clicked, this, [this] { remove(); });
    connect(m_save, &QPushButton::clicked, this, [this] { saveAs(); });
    connect(open, &QPushButton::clicked, this, [this] { load(); });
    m_atOnce->setObjectName(QStringLiteral("openAtOnce"));
    connect(m_atOnce, &QCheckBox::clicked, this, [this](bool on) {
        const int row = m_list->currentRow();
        if (row < 0 || row >= m_layouts.size())
            return;
        DatasetLayout layout = m_layouts.at(row);
        layout.atOnce = on;
        QString error;
        if (!DatasetLayouts::save(layout, &error))
            QMessageBox::warning(this, windowTitle(), error);
        refresh(layout.name);
    });
    refresh();
}

void LayoutsDialog::refresh(const QString &select)
{
    m_layouts = DatasetLayouts::all();
    m_list->clear();
    for (const DatasetLayout &layout : std::as_const(m_layouts))
        m_list->addItem(layout.name);
    int row = m_layouts.isEmpty() ? -1 : 0;
    for (int i = 0; i < m_layouts.size(); ++i) {
        if (m_layouts.at(i).name.compare(select, Qt::CaseInsensitive) == 0)
            row = i;
    }
    m_list->setCurrentRow(row);
    showCurrent();
}

QString LayoutsDialog::current() const
{
    const int row = m_list->currentRow();
    return row >= 0 && row < m_layouts.size() ? m_layouts.at(row).name : QString();
}

QString LayoutsDialog::described(const DatasetLayout &layout)
{
    const IDatasetFormat *format = FormatRegistry::formatById(layout.format);
    QStringList lines{tr("Type: %1").arg(format ? format->displayName() : layout.format), tr("Label files like: %1").arg(layout.labels)};
    if (layout.custom) {
        lines << QString() << tr("Fields:");
        for (const CustomFormat::Field &one : layout.custom->fields)
            lines << QStringLiteral("  %1 = %2").arg(CustomFormat::shown(one.path), CustomFormat::meaningName(one.meaning).replace(QLatin1Char('_'), QLatin1Char(' ')));
        lines << QString();
    }
    if (!layout.version.isEmpty())
        lines << tr("Images: %1").arg(layout.version == QLatin1String(".") ? tr("the ones beside the labels") : layout.version);
    lines << tr("Empty label files: %1").arg(layout.emptyIsNothing ? tr("nothing is on the image") : tr("not labelled yet"));
    switch (layout.series.kind) {
    case SeriesRule::Kind::Automatic: lines << tr("Recordings: as the names say"); break;
    case SeriesRule::Kind::Folder:
        lines << (layout.series.above == 0   ? tr("Recordings: each folder of images")
                  : layout.series.above == 1 ? tr("Recordings: each folder that holds a folder of images")
                                             : tr("Recordings: each folder %1 levels above the images").arg(layout.series.above));
        break;
    case SeriesRule::Kind::Name: lines << tr("Recordings: number %1 in the file name counts the images").arg(layout.series.number + 1); break;
    case SeriesRule::Kind::Alone: lines << tr("Recordings: none, every image is a photo of its own"); break;
    }
    if (!layout.classNames.isEmpty()) {
        lines << QString() << tr("Classes:");
        QStringList found = layout.classNames.keys();
        NaturalOrder::sort(&found);
        for (const QString &one : std::as_const(found))
            lines << QStringLiteral("  %1 = %2").arg(one.startsWith(QLatin1String("class_")) ? one.mid(6) : one, layout.classNames.value(one));
    }
    return lines.join(QLatin1Char('\n'));
}

void LayoutsDialog::showCurrent()
{
    const int row = m_list->currentRow();
    const bool any = row >= 0 && row < m_layouts.size();
    m_about->setText(any ? described(m_layouts.at(row)) : tr("There is no configuration yet."));
    for (QPushButton *button : {m_rename, m_remove, m_save})
        button->setEnabled(any);
    m_atOnce->setEnabled(any);
    m_atOnce->setChecked(any && m_layouts.at(row).atOnce);
}

void LayoutsDialog::rename()
{
    const QString from = current();
    if (from.isEmpty())
        return;
    bool ok = false;
    const QString to = QInputDialog::getText(this, tr("Rename Configuration"), tr("Name:"), QLineEdit::Normal, from, &ok);
    if (!ok || to.simplified() == from)
        return;
    QString error;
    if (!DatasetLayouts::rename(from, to, &error))
        QMessageBox::warning(this, tr("Rename Configuration"), error);
    refresh(to.simplified());
}

void LayoutsDialog::remove()
{
    const QString name = current();
    if (name.isEmpty()
        || QMessageBox::question(this, tr("Delete Configuration"), tr("Delete the configuration \"%1\"? Datasets and projects that were opened with it stay as they are.").arg(name))
               != QMessageBox::Yes) {
        return;
    }
    QString error;
    if (!DatasetLayouts::remove(name, &error))
        QMessageBox::warning(this, tr("Delete Configuration"), error);
    refresh();
}

void LayoutsDialog::saveAs()
{
    const int row = m_list->currentRow();
    if (row < 0 || row >= m_layouts.size())
        return;
    const QString start = QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(m_layouts.at(row).name + QStringLiteral(".dataset.json"));
    const QString path = FileChooser::getSaveFileName(this, tr("Save Configuration"), start, tr("Dataset configurations (*.dataset.json)"));
    QString error;
    if (!path.isEmpty() && !DatasetLayouts::writeFile(m_layouts.at(row), path, &error))
        QMessageBox::warning(this, tr("Save Configuration"), error);
}

void LayoutsDialog::load()
{
    const QString path = FileChooser::getOpenFileName(this, tr("Load Configuration"), QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
                                                      tr("Dataset configurations (*.dataset.json *.json)"));
    if (!path.isEmpty())
        takeFile(path);
}

void LayoutsDialog::takeFile(const QString &path)
{
    QString error;
    std::optional<DatasetLayout> layout = DatasetLayouts::readFile(path, &error);
    if (!layout) {
        QMessageBox::warning(this, tr("Load Configuration"), error);
        return;
    }
    // One that is here already stays, unless it is the same.
    if (std::none_of(m_layouts.cbegin(), m_layouts.cend(), [&](const DatasetLayout &one) { return one == *layout; }))
        layout->name = DatasetLayouts::freeName(layout->name);
    if (!DatasetLayouts::save(*layout, &error))
        QMessageBox::warning(this, tr("Load Configuration"), error);
    refresh(layout->name);
}
