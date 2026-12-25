#include "recipedialog.h"

#include "../core/project.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace {

constexpr int kPicture = 220;

QSpinBox *number(QWidget *parent, int least, int most, int step, const QString &suffix, const QString &name)
{
    auto *box = new QSpinBox(parent);
    box->setRange(least, most);
    box->setSingleStep(step);
    box->setSuffix(suffix);
    box->setObjectName(name);
    return box;
}

QImage drawn(const DatasetTransform::Sample &sample, const LabelSchema &schema, const DatasetRecipe &recipe)
{
    const double scale = double(kPicture) / std::max(1, std::max(sample.image.width(), sample.image.height()));
    QImage picture = sample.image.scaled(sample.image.size() * scale, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
    QPainter p(&picture);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(scale, scale);
    for (const AnnoShape &shape : sample.shapes) {
        const LabelClass *label = schema.findClass(shape.labelId());
        // Joined classes are shown in the colour of the one they become.
        const LabelClass *joined = label && recipe.rename.contains(label->name) ? schema.findClassByName(recipe.rename.value(label->name)) : nullptr;
        QPen pen(joined ? joined->color : label ? label->color : QColor(Qt::gray), 1.6);
        pen.setCosmetic(true);
        p.setPen(pen);
        if (shape.type() == ShapeType::Keypoint || shape.type() == ShapeType::Skeleton) {
            const QVector<QPointF> points = shape.points();
            for (int i = 0; i < points.size(); ++i) {
                if (shape.visibilityAt(i) != PointVisibility::NotLabeled)
                    p.drawEllipse(points.at(i), 2.5 / scale, 2.5 / scale);
            }
        } else {
            const QPolygonF outline(shape.outline());
            if (shape.type() == ShapeType::Polyline)
                p.drawPolyline(outline);
            else
                p.drawPolygon(outline);
        }
    }
    p.end();
    return picture;
}

} // namespace

RecipeDialog::RecipeDialog(const Project &project, const DatasetRecipe &recipe, QWidget *parent)
    : QDialog(parent)
    , m_project(project)
    , m_classes(new QTableWidget(this))
    , m_fit(new QComboBox(this))
    , m_width(number(this, 16, 8192, 32, tr(" px"), QStringLiteral("recipeWidth")))
    , m_height(number(this, 16, 8192, 32, tr(" px"), QStringLiteral("recipeHeight")))
    , m_columns(number(this, 1, 20, 1, QString(), QStringLiteral("recipeColumns")))
    , m_rows(number(this, 1, 20, 1, QString(), QStringLiteral("recipeRows")))
    , m_overlap(number(this, 0, 60, 5, tr(" %"), QStringLiteral("recipeOverlap")))
    , m_empty(new QCheckBox(tr("Also parts on which nothing is labelled"), this))
    , m_grey(new QCheckBox(tr("In grey"), this))
    , m_even(new QCheckBox(tr("Even out the contrast"), this))
    , m_copies(number(this, 0, 20, 1, QString(), QStringLiteral("recipeCopies")))
    , m_mirror(new QCheckBox(tr("Mirrored"), this))
    , m_upsideDown(new QCheckBox(tr("Upside down"), this))
    , m_quarter(new QCheckBox(tr("Turned by 90, 180 or 270 degrees"), this))
    , m_turn(number(this, 0, 180, 1, tr("°"), QStringLiteral("recipeTurn")))
    , m_shear(number(this, 0, 45, 1, tr("°"), QStringLiteral("recipeShear")))
    , m_crop(number(this, 0, 90, 5, tr(" %"), QStringLiteral("recipeCrop")))
    , m_brightness(number(this, 0, 100, 5, tr(" %"), QStringLiteral("recipeBrightness")))
    , m_contrast(number(this, 0, 100, 5, tr(" %"), QStringLiteral("recipeContrast")))
    , m_colour(number(this, 0, 100, 5, tr(" %"), QStringLiteral("recipeColour")))
    , m_blur(new QDoubleSpinBox(this))
    , m_noise(number(this, 0, 100, 5, tr(" %"), QStringLiteral("recipeNoise")))
    , m_holes(number(this, 0, 20, 1, QString(), QStringLiteral("recipeHoles")))
    , m_mosaic(number(this, 0, 100, 10, tr(" %"), QStringLiteral("recipeMosaic")))
    , m_least(number(this, 0, 100, 5, tr(" %"), QStringLiteral("recipeLeast")))
    , m_pictures(new QListWidget(this))
    , m_summary(new QLabel(this))
    , m_later(new QTimer(this))
{
    setWindowTitle(tr("Change Images and Classes"));
    setObjectName(QStringLiteral("recipeDialog"));
    setWindowFlag(Qt::WindowMaximizeButtonHint);

    // ---- classes --------------------------------------------------------------------------
    m_classes->setObjectName(QStringLiteral("recipeClasses"));
    m_classes->setColumnCount(3);
    m_classes->setHorizontalHeaderLabels({tr("Write"), tr("Class"), tr("Is called")});
    m_classes->verticalHeader()->hide();
    m_classes->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_classes->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_classes->setSelectionMode(QAbstractItemView::NoSelection);
    for (const LabelClass &label : project.labelSchema().classes()) {
        const int row = m_classes->rowCount();
        m_classes->insertRow(row);
        auto *write = new QTableWidgetItem;
        write->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        write->setCheckState(Qt::Checked);
        auto *name = new QTableWidgetItem(label.name);
        name->setFlags(Qt::ItemIsEnabled);
        name->setData(Qt::DecorationRole, label.color);
        m_classes->setItem(row, 0, write);
        m_classes->setItem(row, 1, name);
        m_classes->setItem(row, 2, new QTableWidgetItem(label.name));
    }
    auto *classPage = new QWidget(this);
    auto *classLayout = new QVBoxLayout(classPage);
    auto *classHint = new QLabel(tr("Two classes with the same name are joined. Objects of classes that are not ticked are not labelled in the export."), classPage);
    classHint->setWordWrap(true);
    classLayout->addWidget(classHint);
    classLayout->addWidget(m_classes, 1);

    // ---- images ------------------------------------------------------------------------------
    m_fit->setObjectName(QStringLiteral("recipeFit"));
    m_fit->addItem(tr("Leave the size as it is"), int(DatasetRecipe::Fit::Keep));
    m_fit->addItem(tr("Whole image, with grey beside it"), int(DatasetRecipe::Fit::Pad));
    m_fit->addItem(tr("Stretch to the size"), int(DatasetRecipe::Fit::Stretch));
    m_fit->addItem(tr("Fill the size, cut off the rest"), int(DatasetRecipe::Fit::Crop));
    m_fit->addItem(tr("Make smaller, at most this size"), int(DatasetRecipe::Fit::Inside));
    m_columns->setToolTip(tr("Objects that are tiny in a large image are larger in its parts. Use the model on the same parts then."));
    m_overlap->setToolTip(tr("Neighbouring parts share this much, so an object at the edge of one is whole on the other"));
    m_even->setToolTip(tr("Brings out what is in dark or flat images, such as many thermal ones. Do the same when you use the model."));
    auto *size = new QHBoxLayout;
    size->addWidget(m_width);
    size->addWidget(new QLabel(QStringLiteral("×"), this));
    size->addWidget(m_height);
    size->addStretch();
    auto *cut = new QHBoxLayout;
    cut->addWidget(m_columns);
    cut->addWidget(new QLabel(QStringLiteral("×"), this));
    cut->addWidget(m_rows);
    cut->addWidget(new QLabel(tr("sharing"), this));
    cut->addWidget(m_overlap);
    cut->addStretch();
    auto *imagePage = new QWidget(this);
    auto *imageForm = new QFormLayout(imagePage);
    imageForm->addRow(tr("Size:"), m_fit);
    imageForm->addRow(QString(), size);
    imageForm->addRow(tr("Parts:"), cut);
    imageForm->addRow(QString(), m_empty);
    imageForm->addRow(tr("Look:"), m_grey);
    imageForm->addRow(QString(), m_even);
    m_least->setToolTip(tr("Of an object at the edge at least this much must be left on the image, or it is not labelled there"));
    imageForm->addRow(tr("Label from:"), m_least);

    // ---- further training images -----------------------------------------------------------------
    m_blur->setRange(0.0, 10.0);
    m_blur->setSingleStep(0.5);
    m_blur->setSuffix(tr(" px"));
    m_mosaic->setToolTip(tr("So many of the copies are put together from four images"));
    m_holes->setToolTip(tr("Grey patches: the model learns to know an object by any part of it"));
    auto *morePage = new QWidget(this);
    auto *moreForm = new QFormLayout(morePage);
    auto *moreHint = new QLabel(tr("Changed copies of the training images, never of validation or test. RF-DETR here and most trainers make their own while "
                                   "they run: this is for those that do not."), morePage);
    moreHint->setWordWrap(true);
    moreForm->addRow(moreHint);
    moreForm->addRow(tr("Copies of each:"), m_copies);
    moreForm->addRow(QString(), m_mirror);
    moreForm->addRow(QString(), m_upsideDown);
    moreForm->addRow(QString(), m_quarter);
    moreForm->addRow(tr("Turned up to:"), m_turn);
    moreForm->addRow(tr("Sheared up to:"), m_shear);
    moreForm->addRow(tr("Cut off up to:"), m_crop);
    moreForm->addRow(tr("Brightness up to:"), m_brightness);
    moreForm->addRow(tr("Contrast up to:"), m_contrast);
    moreForm->addRow(tr("Colours up to:"), m_colour);
    moreForm->addRow(tr("Blur up to:"), m_blur);
    moreForm->addRow(tr("Noise up to:"), m_noise);
    moreForm->addRow(tr("Patches:"), m_holes);
    moreForm->addRow(tr("Four in one:"), m_mosaic);

    auto *pages = new QTabWidget(this);
    pages->setObjectName(QStringLiteral("recipePages"));
    pages->addTab(imagePage, tr("Images"));
    pages->addTab(classPage, tr("Classes"));
    pages->addTab(morePage, tr("More Training Images"));

    m_pictures->setObjectName(QStringLiteral("recipePictures"));
    m_pictures->setViewMode(QListView::IconMode);
    m_pictures->setIconSize(QSize(kPicture, kPicture));
    m_pictures->setResizeMode(QListView::Adjust);
    m_pictures->setMovement(QListView::Static);
    m_pictures->setWordWrap(true);
    m_pictures->setSelectionMode(QAbstractItemView::NoSelection);
    auto *other = new QPushButton(tr("Other Images"), this);
    other->setObjectName(QStringLiteral("recipeOther"));
    m_summary->setWordWrap(true);
    m_summary->setObjectName(QStringLiteral("recipeSummary"));
    auto *previewBox = new QGroupBox(tr("What comes of it"), this);
    auto *previewLayout = new QVBoxLayout(previewBox);
    previewLayout->addWidget(m_pictures, 1);
    previewLayout->addWidget(m_summary);
    previewLayout->addWidget(other, 0, Qt::AlignLeft);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, this, [this] { setRecipe(DatasetRecipe()); });
    auto *columns = new QHBoxLayout;
    columns->addWidget(pages, 2);
    columns->addWidget(previewBox, 3);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(columns, 1);
    layout->addWidget(buttons);
    resize(1100, 700);

    m_later->setSingleShot(true);
    m_later->setInterval(250);
    connect(m_later, &QTimer::timeout, this, &RecipeDialog::preview);
    const auto changed = [this] {
        updateState();
        m_later->start();
    };
    connect(m_fit, &QComboBox::currentIndexChanged, this, changed);
    connect(m_classes, &QTableWidget::itemChanged, this, changed);
    connect(m_blur, &QDoubleSpinBox::valueChanged, this, changed);
    for (QSpinBox *box : findChildren<QSpinBox *>())
        connect(box, &QSpinBox::valueChanged, this, changed);
    for (QCheckBox *box : findChildren<QCheckBox *>())
        connect(box, &QCheckBox::toggled, this, changed);
    connect(other, &QPushButton::clicked, this, [this] {
        ++m_seed;
        otherImages();
    });

    for (int frame = 0; frame < project.frameCount(); ++frame) {
        if (!project.resolvedShapes(frame).isEmpty() && !project.annotationsAt(frame).isLeftOut())
            m_labelled << frame;
    }
    setRecipe(recipe);
    otherImages();
}

void RecipeDialog::setRecipe(const DatasetRecipe &r)
{
    for (int row = 0; row < m_classes->rowCount(); ++row) {
        const QString name = m_classes->item(row, 1)->text();
        m_classes->item(row, 0)->setCheckState(r.leaveOut.contains(name) ? Qt::Unchecked : Qt::Checked);
        m_classes->item(row, 2)->setText(r.rename.value(name, name));
    }
    m_fit->setCurrentIndex(std::max(0, m_fit->findData(int(r.fit))));
    m_width->setValue(r.size.width());
    m_height->setValue(r.size.height());
    m_columns->setValue(r.columns);
    m_rows->setValue(r.rows);
    m_overlap->setValue(qRound(100 * r.overlap));
    m_empty->setChecked(r.emptyParts);
    m_grey->setChecked(r.grey);
    m_even->setChecked(r.evenContrast);
    m_copies->setValue(r.copies);
    m_mirror->setChecked(r.mirror);
    m_upsideDown->setChecked(r.upsideDown);
    m_quarter->setChecked(r.quarterTurns);
    m_turn->setValue(qRound(r.turn));
    m_shear->setValue(qRound(r.shear));
    m_crop->setValue(qRound(100 * r.crop));
    m_brightness->setValue(qRound(100 * r.brightness));
    m_contrast->setValue(qRound(100 * r.contrast));
    m_colour->setValue(qRound(100 * r.colour));
    m_blur->setValue(r.blur);
    m_noise->setValue(qRound(100 * r.noise));
    m_holes->setValue(r.holes);
    m_mosaic->setValue(qRound(100 * r.mosaic));
    m_least->setValue(qRound(100 * r.leastVisible));
    m_seed = r.seed;
    updateState();
}

DatasetRecipe RecipeDialog::recipe() const
{
    DatasetRecipe r;
    for (int row = 0; row < m_classes->rowCount(); ++row) {
        const QString name = m_classes->item(row, 1)->text(), called = m_classes->item(row, 2)->text().simplified();
        if (m_classes->item(row, 0)->checkState() != Qt::Checked)
            r.leaveOut << name;
        else if (!called.isEmpty() && called != name)
            r.rename.insert(name, called);
    }
    r.fit = DatasetRecipe::Fit(m_fit->currentData().toInt());
    r.size = QSize(m_width->value(), m_height->value());
    r.columns = m_columns->value();
    r.rows = m_rows->value();
    r.overlap = m_overlap->value() / 100.0;
    r.emptyParts = m_empty->isChecked();
    r.grey = m_grey->isChecked();
    r.evenContrast = m_even->isChecked();
    r.copies = m_copies->value();
    r.mirror = m_mirror->isChecked();
    r.upsideDown = m_upsideDown->isChecked();
    r.quarterTurns = m_quarter->isChecked();
    r.turn = m_turn->value();
    r.shear = m_shear->value();
    r.crop = m_crop->value() / 100.0;
    r.brightness = m_brightness->value() / 100.0;
    r.contrast = m_contrast->value() / 100.0;
    r.colour = m_colour->value() / 100.0;       // grey images keep theirs, each by itself
    r.blur = m_blur->value();
    r.noise = m_noise->value() / 100.0;
    r.holes = m_holes->value();
    r.mosaic = m_mosaic->value() / 100.0;
    r.leastVisible = m_least->value() / 100.0;
    r.seed = m_seed;
    return r;
}

void RecipeDialog::updateState()
{
    const bool sized = DatasetRecipe::Fit(m_fit->currentData().toInt()) != DatasetRecipe::Fit::Keep;
    m_width->setEnabled(sized);
    m_height->setEnabled(sized);
    const bool cuts = m_columns->value() > 1 || m_rows->value() > 1;
    m_overlap->setEnabled(cuts);
    m_empty->setEnabled(cuts);
    const bool copies = m_copies->value() > 0;
    for (QWidget *widget : {static_cast<QWidget *>(m_mirror), static_cast<QWidget *>(m_upsideDown), static_cast<QWidget *>(m_quarter), static_cast<QWidget *>(m_turn),
                            static_cast<QWidget *>(m_shear), static_cast<QWidget *>(m_crop), static_cast<QWidget *>(m_brightness), static_cast<QWidget *>(m_contrast),
                            static_cast<QWidget *>(m_blur), static_cast<QWidget *>(m_noise), static_cast<QWidget *>(m_holes), static_cast<QWidget *>(m_mosaic)})
        widget->setEnabled(copies);
    m_colour->setEnabled(copies);
    m_colour->setToolTip(m_shownGrey ? tr("The images shown here are grey or infrared: only those in colour are changed") : QString());
    m_summary->setText(recipe().summary());
}

void RecipeDialog::otherImages()
{
    // Some from the whole dataset, spread and not the first ones.
    m_shown.clear();
    const int count = std::min<int>(4, int(m_labelled.size()));
    for (int i = 0; i < count; ++i)
        m_shown << m_labelled.at(int((quint64(m_seed) * 7919u + quint64(i) * quint64(m_labelled.size()) / quint64(count)) % quint64(m_labelled.size())));
    // Grey images have no colours to change. Others of the dataset may have.
    m_shownGrey = !m_shown.isEmpty() && std::all_of(m_shown.cbegin(), m_shown.cend(), [this](int frame) {
        const QImage small = m_project.frameAt(frame).scaled(16, 16, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        for (int y = 0; y < small.height(); ++y) {
            for (int x = 0; x < small.width(); ++x) {
                const QColor c = small.pixelColor(x, y);
                if (std::max({c.red(), c.green(), c.blue()}) - std::min({c.red(), c.green(), c.blue()}) > 6)
                    return false;
            }
        }
        return true;
    });
    updateState();
    preview();
}

void RecipeDialog::preview()
{
    m_pictures->clear();
    const DatasetRecipe now = recipe();
    for (int frame : std::as_const(m_shown)) {
        const QVector<DatasetTransform::Sample> samples = DatasetTransform::samplesOf(m_project, frame, DatasetPart::Train, now, m_labelled);
        int shown = 0;
        for (const DatasetTransform::Sample &sample : samples) {
            if (++shown > (now.cuts() ? 6 : 3))
                break;
            auto *item = new QListWidgetItem(QIcon(QPixmap::fromImage(drawn(sample, m_project.labelSchema(), now))),
                                             QStringLiteral("%1\n%2 × %3%4").arg(m_project.frameLabel(frame)).arg(sample.image.width()).arg(sample.image.height())
                                                 .arg(sample.what.isEmpty() ? QString() : QStringLiteral(", ") + sample.what),
                                             m_pictures);
            item->setFlags(Qt::ItemIsEnabled);
        }
    }
    if (m_shown.isEmpty())
        m_summary->setText(tr("There are no labelled images yet."));
}
