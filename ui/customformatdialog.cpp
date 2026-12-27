#include "customformatdialog.h"

#include "theme.h"

#include "../core/fileio.h"
#include "../core/labelschema.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using Meaning = CustomFormat::Meaning;

namespace {

enum Column { Field, Examples, Means };

QString meaningText(Meaning meaning)
{
    switch (meaning) {
    case Meaning::None: return CustomFormatDialog::tr("Not used");
    case Meaning::Image: return CustomFormatDialog::tr("The image's file");
    case Meaning::ImageWidth: return CustomFormatDialog::tr("Width of the image");
    case Meaning::ImageHeight: return CustomFormatDialog::tr("Height of the image");
    case Meaning::Part: return CustomFormatDialog::tr("Training, validation or test");
    case Meaning::ImageClass: return CustomFormatDialog::tr("Class of the whole image");
    case Meaning::Caption: return CustomFormatDialog::tr("Caption of the image");
    case Meaning::Question: return CustomFormatDialog::tr("Question about the image");
    case Meaning::Answer: return CustomFormatDialog::tr("Answer to the question");
    case Meaning::ImageText: return CustomFormatDialog::tr("Text that can be read in the image");
    case Meaning::ImageId: return CustomFormatDialog::tr("Number of the image, in the list of images");
    case Meaning::ImageRef: return CustomFormatDialog::tr("Number of the object's image");
    case Meaning::Class: return CustomFormatDialog::tr("Class of the object");
    case Meaning::Box: return CustomFormatDialog::tr("Box, all numbers together");
    case Meaning::Left: return CustomFormatDialog::tr("Box: left side (x)");
    case Meaning::Top: return CustomFormatDialog::tr("Box: top side (y)");
    case Meaning::Right: return CustomFormatDialog::tr("Box: right side");
    case Meaning::Bottom: return CustomFormatDialog::tr("Box: bottom side");
    case Meaning::Width: return CustomFormatDialog::tr("Box: width");
    case Meaning::Height: return CustomFormatDialog::tr("Box: height");
    case Meaning::MiddleX: return CustomFormatDialog::tr("Box: middle, across");
    case Meaning::MiddleY: return CustomFormatDialog::tr("Box: middle, down");
    case Meaning::Angle: return CustomFormatDialog::tr("Box: how far it is turned");
    case Meaning::Outline: return CustomFormatDialog::tr("Outline or mask");
    case Meaning::Mask: return CustomFormatDialog::tr("File with a picture of the mask");
    case Meaning::Points: return CustomFormatDialog::tr("Key points");
    case Meaning::Track: return CustomFormatDialog::tr("Number of the track");
    case Meaning::Score: return CustomFormatDialog::tr("How sure a model was");
    case Meaning::Words: return CustomFormatDialog::tr("Words written on the object");
    case Meaning::Phrase: return CustomFormatDialog::tr("Phrase that describes the object");
    case Meaning::Property: return CustomFormatDialog::tr("Property of the object, kept as it is");
    case Meaning::ClassId: return CustomFormatDialog::tr("Number of a class, in the list of classes");
    case Meaning::ClassName: return CustomFormatDialog::tr("Name of a class, in the list of classes");
    }
    return {};
}

} // namespace

// ---- the image with its labels --------------------------------------------------------------

CustomPreview::CustomPreview(QWidget *parent) : QWidget(parent)
{
    setMinimumSize(320, 240);
}

void CustomPreview::show(const QImage &image, const CustomFormats::Shown &shown)
{
    m_image = image;
    m_shown = shown;
    m_why.clear();
    update();
}

void CustomPreview::clear(const QString &why)
{
    m_image = QImage();
    m_shown = CustomFormats::Shown();
    m_why = why;
    update();
}

void CustomPreview::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.fillRect(rect(), Theme::Color::canvas());
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    if (m_image.isNull()) {
        painter.setPen(Theme::Color::muted());
        painter.drawText(rect().adjusted(20, 20, -20, -20), Qt::AlignCenter | Qt::TextWordWrap, m_why);
        return;
    }
    // Texts about the image go below it.
    QString below = m_shown.classes.join(QStringLiteral(", "));
    for (const QString &text : m_shown.texts.mid(0, 4))
        below += (below.isEmpty() ? QString() : QStringLiteral("\n")) + text;
    QRectF room = QRectF(rect()).adjusted(6, 6, -6, -6);
    if (!below.isEmpty()) {
        const QRectF text = painter.boundingRect(room, Qt::AlignLeft | Qt::AlignBottom | Qt::TextWordWrap, below);
        const double height = std::min(text.height(), room.height() * 0.4);
        painter.setPen(Theme::Color::text());
        painter.drawText(QRectF(room.left(), room.bottom() - height, room.width(), height), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, below);
        room.setBottom(room.bottom() - height - 8);
    }
    const QSizeF size = QSizeF(m_shown.size).scaled(room.size(), Qt::KeepAspectRatio);
    const QRectF place(room.center() - QPointF(size.width() / 2, size.height() / 2), size);
    painter.drawImage(place, m_image);
    painter.setClipRect(place.adjusted(-3, -3, 3, 3));
    const double sx = place.width() / m_shown.size.width(), sy = place.height() / m_shown.size.height();
    const auto at = [&](const QPointF &p) { return QPointF(place.left() + p.x() * sx, place.top() + p.y() * sy); };
    QStringList names;
    for (const auto &[shape, name] : std::as_const(m_shown.objects)) {
        if (!names.contains(name))
            names.append(name);
        const QColor color = LabelSchema::suggestedColorForIndex(int(names.indexOf(name)));
        painter.setPen(QPen(color, 2));
        QPolygonF outline;
        const QVector<QPointF> points = shape.isBoxLike() ? shape.rotatedRectCorners() : shape.points();
        for (const QPointF &p : points)
            outline << at(p);
        if (shape.type() == ShapeType::Skeleton || shape.type() == ShapeType::Keypoint) {
            painter.setBrush(color);
            for (int i = 0; i < outline.size(); ++i) {
                if (shape.visibilityAt(i) != PointVisibility::NotLabeled)
                    painter.drawEllipse(outline.at(i), 3, 3);
            }
        } else {
            QColor inside = color;
            inside.setAlpha(40);
            painter.setBrush(inside);
            painter.drawPolygon(outline);
        }
        if (!name.isEmpty() && !outline.isEmpty()) {
            const QRectF box = outline.boundingRect();
            const QRectF label = painter.fontMetrics().boundingRect(name).adjusted(-3, -1, 3, 1);
            const QRectF where(QPointF(std::clamp(box.left(), place.left(), std::max(place.left(), place.right() - label.width())), std::max(place.top(), box.top() - label.height())), label.size());
            painter.fillRect(where, QColor(0, 0, 0, 160));
            painter.setPen(color);
            painter.drawText(where, Qt::AlignCenter, name);
        }
    }
}

// ---- the window -------------------------------------------------------------------------------

CustomFormatDialog::CustomFormatDialog(std::shared_ptr<const FolderScan> scan, const DatasetSource &source, QWidget *parent)
    : QDialog(parent)
    , m_scan(std::move(scan))
    , m_files(new QComboBox(this))
    , m_tableRow(new QWidget(this))
    , m_separator(new QComboBox(this))
    , m_heads(new QCheckBox(tr("The first row names the columns"), this))
    , m_fields(new QTableWidget(0, 3, this))
    , m_boxRow(new QWidget(this))
    , m_form(new QComboBox(this))
    , m_units(new QComboBox(this))
    , m_radians(new QCheckBox(tr("Angles in radians"), this))
    , m_fit(new QLabel(this))
    , m_preview(new CustomPreview(this))
    , m_name(new QLabel(this))
    , m_before(new QPushButton(tr("Previous"), this))
    , m_next(new QPushButton(tr("Next"), this))
    , m_again(new QPushButton(tr("Suggest Again"), this))
    , m_ok(nullptr)
{
    setWindowTitle(tr("Custom Format"));
    setObjectName(QStringLiteral("customFormat"));
    m_sources = CustomFormats::labelFiles(*m_scan);
    m_sources.removeIf([&](const DatasetSource &one) { return one.files == source.files; });
    if (!source.files.isEmpty())
        m_sources.prepend(source);
    for (const DatasetSource &one : std::as_const(m_sources)) {
        const QString first = one.files.value(0).isEmpty() ? tr("the main folder") : QDir::toNativeSeparators(one.files.value(0));
        m_files->addItem(one.files.size() == 1 && one.labelFileCount <= 1 ? first : tr("%1 files, such as in %2").arg(one.labelFileCount).arg(first));
    }

    auto *intro = new QLabel(tr("PicAnnotate does not know this kind of label file. Below is what it thinks each field means. Look at the images: when the labels sit where they belong, it is right. "
                                "Otherwise change the meaning of a field."), this);
    intro->setWordWrap(true);

    for (const auto &[text, c] : {std::pair{tr("Comma"), QLatin1Char(',')}, std::pair{tr("Semicolon"), QLatin1Char(';')}, std::pair{tr("Tab"), QLatin1Char('\t')}, std::pair{tr("Blanks"), QLatin1Char(' ')}, std::pair{tr("Upright line |"), QLatin1Char('|')}})
        m_separator->addItem(text, QString(c));
    auto *tableRow = new QHBoxLayout(m_tableRow);
    tableRow->setContentsMargins(0, 0, 0, 0);
    tableRow->addWidget(new QLabel(tr("Between the columns:"), this));
    tableRow->addWidget(m_separator);
    tableRow->addWidget(m_heads);
    tableRow->addStretch(1);

    m_fields->setObjectName(QStringLiteral("customFields"));
    m_fields->setHorizontalHeaderLabels({tr("Field"), tr("Examples"), tr("What it is")});
    m_fields->verticalHeader()->hide();
    m_fields->horizontalHeader()->setSectionResizeMode(Examples, QHeaderView::Stretch);
    m_fields->setSelectionMode(QAbstractItemView::NoSelection);
    m_fields->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_fields->setColumnWidth(Field, 190);
    m_fields->setColumnWidth(Means, 250);

    m_form->addItems({tr("left, top, right, bottom"), tr("left, top, width, height"), tr("middle across, middle down, width, height"), tr("top, left, bottom, right"), tr("left, right, top, bottom")});
    m_units->addItems({tr("pixels"), tr("parts of the image, 0 to 1"), tr("percent of the image, 0 to 100"), tr("thousandths of the image, 0 to 1000")});
    auto *boxRow = new QHBoxLayout(m_boxRow);
    boxRow->setContentsMargins(0, 0, 0, 0);
    boxRow->addWidget(new QLabel(tr("The numbers are:"), this));
    boxRow->addWidget(m_form);
    boxRow->addWidget(new QLabel(tr("in"), this));
    boxRow->addWidget(m_units);
    boxRow->addWidget(m_radians);
    boxRow->addStretch(1);
    m_fit->setWordWrap(true);

    auto *left = new QWidget(this);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    auto *filesRow = new QHBoxLayout;
    filesRow->addWidget(new QLabel(tr("Label files:"), this));
    filesRow->addWidget(m_files, 1);
    filesRow->addWidget(m_again);
    leftLayout->addLayout(filesRow);
    leftLayout->addWidget(m_tableRow);
    leftLayout->addWidget(m_fields, 1);
    leftLayout->addWidget(m_boxRow);
    auto *right = new QWidget(this);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->addWidget(m_preview, 1);
    auto *turn = new QHBoxLayout;
    turn->addWidget(m_before);
    turn->addWidget(m_name, 1);
    turn->addWidget(m_next);
    m_name->setAlignment(Qt::AlignCenter);
    rightLayout->addLayout(turn);
    auto *split = new QSplitter(this);
    split->addWidget(left);
    split->addWidget(right);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    split->setChildrenCollapsible(false);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    m_ok->setText(tr("Use This Format"));
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addWidget(split, 1);
    layout->addWidget(m_fit);
    layout->addWidget(buttons);
    const QSize room = (screen() ? screen() : QApplication::primaryScreen())->availableSize();
    resize(std::min(room.width() - 60, 1240), std::min(room.height() - 90, 760));

    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_before, &QPushButton::clicked, this, [this] { showImage(-1); });
    connect(m_next, &QPushButton::clicked, this, [this] { showImage(1); });
    connect(m_again, &QPushButton::clicked, this, [this] { open(std::nullopt); });
    connect(m_files, &QComboBox::activated, this, [this](int index) {
        m_source = index;
        open(std::nullopt);
    });
    // Another way to cut the rows makes other fields.
    const auto cut = [this] {
        CustomFormat bare;
        bare.kind = PlainTree::Kind::Table;
        if (m_format.kind == PlainTree::Kind::Sheet)
            bare.kind = m_format.kind;
        bare.table = {m_separator->currentData().toString().at(0), m_heads->isChecked()};
        open(bare);
    };
    connect(m_separator, &QComboBox::activated, this, cut);
    connect(m_heads, &QCheckBox::clicked, this, cut);
    connect(m_form, &QComboBox::activated, this, [this](int index) {
        m_format.boxForm = CustomFormat::BoxForm(index);
        changed();
    });
    connect(m_units, &QComboBox::activated, this, [this](int index) {
        m_format.units = CustomFormat::Units(index);
        changed();
    });
    connect(m_radians, &QCheckBox::clicked, this, [this](bool on) {
        m_format.radians = on;
        changed();
    });
}

bool CustomFormatDialog::readFirst()
{
    if (m_sources.isEmpty()) {
        QMessageBox::information(parentWidget(), windowTitle(), tr("There are no label files in this folder that could be read: no JSON, YAML, XML, CSV, text, Excel or Parquet."));
        return false;
    }
    const std::shared_ptr<const CustomFormat> known = m_sources.first().custom;
    open(known ? std::optional<CustomFormat>(*known) : std::nullopt);
    return m_bench != nullptr;
}

DatasetSource CustomFormatDialog::source() const
{
    DatasetSource source = m_sources.value(m_source);
    source.formatId = CustomFormats::formatId();
    source.custom = std::make_shared<CustomFormat>(m_format);
    return source;
}

void CustomFormatDialog::open(const std::optional<CustomFormat> &format)
{
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    const std::shared_ptr<CustomFormats::Bench> bench = CustomFormats::Bench::open(m_scan, m_sources.value(m_source), format, &error);
    QApplication::restoreOverrideCursor();
    if (!bench) {
        if (isVisible()) {
            m_bench.reset();
            m_fields->setRowCount(0);
            m_preview->clear(error);
            m_fit->setText(error);
            m_ok->setEnabled(false);
        } else {
            QMessageBox::warning(parentWidget(), windowTitle(), error);
        }
        return;
    }
    m_bench = bench;
    m_format = bench->suggestion().format;
    m_shown = bench->shown();
    m_at = 0;
    showFields();
    showFit();
    showImage(0);
}

void CustomFormatDialog::showFields()
{
    m_filling = true;
    const bool table = m_format.kind == PlainTree::Kind::Table || m_format.kind == PlainTree::Kind::Text;
    m_tableRow->setVisible(table || m_format.kind == PlainTree::Kind::Sheet);
    m_separator->setEnabled(table);
    m_separator->setCurrentIndex(std::max(0, m_separator->findData(QString(m_format.table.separator))));
    m_heads->setChecked(m_format.table.heads);

    const QVector<CustomFormats::FieldSeen> &fields = m_bench->suggestion().fields;
    m_fields->setRowCount(int(fields.size()));
    for (int row = 0; row < fields.size(); ++row) {
        const CustomFormats::FieldSeen &one = fields.at(row);
        auto *name = new QTableWidgetItem(CustomFormat::shown(one.path));
        name->setToolTip(name->text());
        m_fields->setItem(row, Field, name);
        auto *examples = new QTableWidgetItem(one.examples.join(QStringLiteral("   |   ")));
        examples->setToolTip(one.examples.join(QLatin1Char('\n')));
        examples->setForeground(Theme::Color::muted());
        m_fields->setItem(row, Examples, examples);
        auto *means = new QComboBox;
        for (Meaning meaning : CustomFormat::allMeanings())
            means->addItem(meaningText(meaning), int(meaning));
        means->setMaxVisibleItems(20);
        // The wheel scrolls the table; it does not change a meaning in passing.
        means->setFocusPolicy(Qt::StrongFocus);
        connect(means, &QComboBox::activated, this, [this, row, means] { setMeaning(row, Meaning(means->currentData().toInt())); });
        m_fields->setCellWidget(row, Means, means);
    }
    m_fields->resizeRowsToContents();
    m_filling = false;
    changed();
}

void CustomFormatDialog::setMeaning(int row, Meaning meaning)
{
    m_format.set(m_bench->suggestion().fields.at(row).path, meaning);
    changed();
}

void CustomFormatDialog::changed()
{
    if (m_filling || !m_bench)
        return;
    if (!(m_format == m_bench->suggestion().format)) {
        m_bench->change(m_format);
        m_shown = m_bench->shown();
    }
    const QVector<CustomFormats::FieldSeen> &fields = m_bench->suggestion().fields;
    for (int row = 0; row < m_fields->rowCount() && row < fields.size(); ++row) {
        Meaning meaning = Meaning::None;
        for (const CustomFormat::Field &one : std::as_const(m_format.fields)) {
            if (one.path == fields.at(row).path)
                meaning = one.meaning;
        }
        auto *means = qobject_cast<QComboBox *>(m_fields->cellWidget(row, Means));
        means->setCurrentIndex(means->findData(int(meaning)));
        QFont font = m_fields->font();
        font.setBold(meaning != Meaning::None);
        m_fields->item(row, Field)->setFont(font);
    }
    const bool box = m_format.field(Meaning::Box);
    const bool placed = std::any_of(m_format.fields.cbegin(), m_format.fields.cend(), [](const CustomFormat::Field &one) { return CustomFormat::isOfBox(one.meaning) || one.meaning == Meaning::Outline || one.meaning == Meaning::Points; });
    m_boxRow->setVisible(placed);
    m_form->setVisible(box);
    m_form->setCurrentIndex(int(m_format.boxForm));
    m_units->setCurrentIndex(int(m_format.units));
    m_radians->setVisible(m_format.field(Meaning::Angle));
    m_radians->setChecked(m_format.radians);
    showFit();
    showImage(0);
}

void CustomFormatDialog::showFit()
{
    const CustomFormats::Suggestion &now = m_bench->suggestion();
    const QString missing = now.format.missing();
    QStringList says;
    bool good = missing.isEmpty();
    if (!missing.isEmpty()) {
        says << missing;
    } else {
        const int images = int(std::lround(now.imagesFound * 100));
        says << (images == 100 ? tr("The images of all labels that were tried are there.") : images == 0 ? tr("None of the images were found.") : tr("%1 % of the images were found.").arg(images));
        good = images >= 90;
        if (now.objects > 0) {
            const int boxes = int(std::floor(now.boxesFit * 100));
            says << (boxes >= 100 ? tr("All %1 objects that were tried lie on their image.").arg(now.objects) : tr("%1 % of %2 objects lie on their image.").arg(boxes).arg(now.objects));
            good = good && boxes >= 95;
        }
    }
    says += now.doubts;
    m_fit->setStyleSheet(good && now.doubts.isEmpty() ? QStringLiteral("color: #58c98b;") : QStringLiteral("color: #f0b95a;"));
    m_fit->setText(says.join(QLatin1Char(' ')));
    m_ok->setEnabled(now.isUsable());
}

void CustomFormatDialog::showImage(int step)
{
    const bool any = !m_shown.isEmpty();
    m_at = any ? int((m_at + step + m_shown.size()) % m_shown.size()) : 0;
    m_before->setEnabled(m_shown.size() > 1);
    m_next->setEnabled(m_shown.size() > 1);
    if (!any) {
        m_preview->clear(tr("No image was found for these labels. Which field gives the image's file?"));
        m_name->clear();
        return;
    }
    const CustomFormats::Shown &one = m_shown.at(m_at);
    m_name->setText(tr("%1 (%2 of %3)").arg(one.path.section(QLatin1Char('/'), -1)).arg(m_at + 1).arg(m_shown.size()));
    m_preview->show(FileIO::readImage(one.path), one);
}
