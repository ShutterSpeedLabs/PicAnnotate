#include "datasetsummarydialog.h"

#include "../ai/clipclassifier.h"
#include "../ai/smalltalker.h"
#include "../core/fileio.h"
#include "../io/customformat.h"
#include "../io/formatregistry.h"
#include "../io/imageobjects.h"
#include "../remote/remotedisk.h"
#include "customformatdialog.h"
#include "layoutsdialog.h"
#include "progressrunner.h"
#include "thumbnails.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QThread>
#include <QVBoxLayout>

#include <opencv2/core.hpp>

#include <algorithm>
#include <numeric>

namespace {

QString number(int n)
{
    return QLocale().toString(n);
}

// "person 4,470, car 7,133 and 10 more", the most frequent first.
QString topClasses(const LabelSchema &schema, const QHash<int, int> &uses)
{
    QVector<QPair<int, QString>> used;
    for (const LabelClass &label : schema.classes()) {
        if (uses.value(label.id) > 0)
            used.append({uses.value(label.id), label.name});
    }
    std::stable_sort(used.begin(), used.end(),
                     [](const auto &a, const auto &b) { return a.first > b.first; });
    constexpr int kShown = 8;
    QStringList parts;
    for (int i = 0; i < used.size() && i < kShown; ++i)
        parts << QStringLiteral("%1 %2").arg(used.at(i).second, number(used.at(i).first));
    QString text = parts.join(QStringLiteral(", "));
    if (used.size() > kShown)
        text += QObject::tr(" and %1 more").arg(used.size() - kShown);
    return text;
}

constexpr int kExamples = 4;
constexpr int kExampleSize = 44;
enum Column { Number, Name, Objects, Examples };
constexpr int kOriginRole = Qt::UserRole + 1;    // of the name
constexpr int kClassRole = Qt::UserRole + 2;     // the class's id, at its number

// Words that CLIP compares the pictures with: what people make datasets of.
const QStringList &everydayThings()
{
    static const QStringList kThings{
        "pedestrian", "group of people", "cyclist", "motorcyclist", "person on a scooter", "child", "baby carriage", "wheelchair", "head", "face", "hand",
        "car", "truck", "bus", "van", "train", "tram", "bicycle", "motorcycle", "tractor", "trailer", "boat", "ship", "airplane", "helicopter", "drone",
        "dog", "cat", "horse", "cow", "sheep", "pig", "chicken", "deer", "bird", "fish", "insect",
        "traffic light", "traffic sign", "road", "street lamp", "traffic cone", "bench", "building", "window", "door", "bridge", "fence", "pole",
        "tree", "flower", "leaf", "fruit", "apple", "tomato", "weed", "grass",
        "helmet", "safety vest", "bag", "backpack", "bottle", "cup", "box", "pallet", "forklift", "chair", "table", "phone", "computer", "knife", "gun",
        "fire", "smoke", "water", "crack", "hole", "rust", "scratch", "solar panel", "power line", "number plate", "text", "logo", "wound", "tumour"};
    return kThings;
}

} // namespace

DatasetSummaryDialog::DatasetSummaryDialog(const DatasetDetector::Result &found, int first,
                                           const QString &openText, QWidget *parent)
    : QDialog(parent)
    , m_found(found)
    , m_shown(first)
    , m_form(new QFormLayout)
    , m_layoutCombo(new QComboBox(this))
    , m_table(new QTableWidget(0, 4, this))
    , m_guess(new QPushButton(tr("Guess Names From the Pictures"), this))
    , m_emptyCombo(new QComboBox(this))
    , m_seriesCombo(new QComboBox(this))
    , m_words(new QLineEdit(this))
    , m_take(new QPushButton(tr("Fill In"), this))
    , m_said(new QLabel(this))
    , m_remember(new QCheckBox(this))
    , m_name(new QLineEdit(this))
    , m_beside(new QCheckBox(tr("Also keep it as a file beside the dataset's folder"), this))
    , m_atOnce(new QCheckBox(tr("Next time, open such a folder at once when nothing in it is new"), this))
    , m_format(new QPushButton(this))
    , m_sourceCombo(new QComboBox(this))
    , m_offers(new QWidget(this))
    , m_readAgain(new QPushButton(tr("Read Again"), this))
    , m_versionLabel(new QLabel(tr("Image version:"), this))
    , m_versionCombo(new QComboBox(this))
    , m_images(new QLabel(this))
    , m_labels(new QLabel(this))
    , m_classes(new QLabel(this))
    , m_notes(new QPlainTextEdit(this))
{
    setWindowTitle(tr("Dataset"));
    for (const DatasetSource &source : m_found.sources)
        m_sourceCombo->addItem(sourceTitle(source));
    m_sourceCombo->setCurrentIndex(first);
    m_sourceCombo->setToolTip(tr("What the folder was recognised as. Choose another if this is wrong, "
                                 "or if the folder holds several sets of labels."));
    m_versionCombo->setToolTip(tr("The same images are there in more than one version. The labels were "
                                  "made on the one chosen here, as far as that can be told."));
    for (QLabel *label : {m_images, m_labels, m_classes})
        label->setWordWrap(true);
    m_notes->setReadOnly(true);
    m_notes->setMinimumHeight(90);
    m_notes->setMaximumHeight(170);

    // A path has no spaces to break a line at; an invisible one after each folder
    // lets a long one wrap.
    auto *folder = new QLabel(RemoteDisk::shown(m_found.scan->root())
                                  .replace(QDir::separator(), QString(QDir::separator()) + QChar(0x200b)),
                              this);
    folder->setWordWrap(true);
    folder->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_layoutCombo->setToolTip(tr("What you have set for folders like this one, kept under a name"));
    auto *manage = new QPushButton(tr("Manage..."), this);
    manage->setToolTip(tr("Rename and delete configurations, or share them as files"));
    auto *layouts = new QHBoxLayout;
    layouts->addWidget(m_layoutCombo, 1);
    layouts->addWidget(manage);

    m_table->setHorizontalHeaderLabels({tr("In the labels"), tr("Name"), tr("Objects"), tr("Examples")});
    m_table->verticalHeader()->hide();
    m_table->verticalHeader()->setDefaultSectionSize(kExampleSize + 6);
    m_table->horizontalHeader()->setSectionResizeMode(Name, QHeaderView::Stretch);
    m_table->setColumnWidth(Number, 90);
    m_table->setColumnWidth(Objects, 80);
    m_table->setColumnWidth(Examples, kExamples * (kExampleSize + 4) + 8);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::AllEditTriggers);
    m_table->setToolTip(tr("Click a name to change it. Classes with the same name become one."));
    m_guess->setToolTip(tr("Compares the examples with about 90 everyday things. Often wrong, most of all on infrared images."));
    auto *names = new QVBoxLayout;
    names->setContentsMargins(0, 0, 0, 0);
    names->addWidget(m_classes);
    names->addWidget(m_table);
    names->addWidget(m_guess, 0, Qt::AlignLeft);
    auto *classRow = new QWidget(this);
    classRow->setLayout(names);

    m_emptyCombo->addItem(tr("Nobody has labelled these images yet"), false);
    m_emptyCombo->addItem(tr("There is nothing to label on these images"), true);
    m_seriesCombo->setToolTip(tr("Images of one recording are nearly the same. An export for training puts all of them into the "
                                 "same part, so that the scores can be trusted."));
    m_words->setPlaceholderText(tr("For example: 3 is cyclist, empty files mean nobody is there, use the images in rgb"));
    auto *words = new QHBoxLayout;
    words->addWidget(m_words, 1);
    words->addWidget(m_take);
    m_said->setWordWrap(true);

    auto *form = m_form;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->addRow(tr("Folder:"), folder);
    auto *type = new QHBoxLayout;
    type->addWidget(m_sourceCombo, 1);
    type->addWidget(m_format);
    form->addRow(tr("Type:"), type);
    form->addRow(tr("Configuration:"), layouts);
    form->addRow(m_offers);
    form->addRow(m_versionLabel, m_versionCombo);
    form->addRow(tr("Images:"), m_images);
    form->addRow(tr("Labels:"), m_labels);
    form->addRow(tr("Classes:"), classRow);
    form->addRow(tr("Empty label files:"), m_emptyCombo);
    form->addRow(tr("Recordings:"), m_seriesCombo);
    form->addRow(tr("In your own words:"), words);
    form->addRow(QString(), m_said);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_openButton = buttons->button(QDialogButtonBox::Ok);
    m_openButton->setText(openText);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *inside = new QWidget;
    auto *content = new QVBoxLayout(inside);
    content->setContentsMargins(0, 0, 0, 0);
    content->addLayout(form);
    content->addWidget(new QLabel(tr("Notes:"), this));
    content->addWidget(m_notes);
    content->addStretch(1);
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(inside);
    auto *remember = new QHBoxLayout;
    remember->addWidget(m_remember);
    remember->addWidget(m_name, 1);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(scroll, 1);
    layout->addLayout(remember);
    layout->addWidget(m_beside);
    layout->addWidget(m_atOnce);
    layout->addWidget(buttons);

    m_beside->setObjectName(QStringLiteral("besideFolder"));
    m_atOnce->setObjectName(QStringLiteral("openAtOnce"));
    m_format->setObjectName(QStringLiteral("customFormatButton"));
    m_readAgain->setObjectName(QStringLiteral("readAgain"));
    m_readAgain->setToolTip(tr("Reads the dataset with what is chosen here, to see its numbers. Opening it does so as well."));
    m_readAgain->hide();
    connect(m_readAgain, &QPushButton::clicked, this, [this] {
        const DatasetLayout now = layoutNow();
        m_found.sources[m_shown].choices = offersNow();
        choose(m_shown, m_dataset.version);
        showLayout(now);
    });
    connect(m_format, &QPushButton::clicked, this, [this] { setUpFormat(); });
    connect(m_remember, &QCheckBox::toggled, this, [this](bool on) {
        m_beside->setEnabled(on);
        m_atOnce->setEnabled(on);
    });
    connect(manage, &QPushButton::clicked, this, [this] {
        LayoutsDialog dialog(this);
        dialog.exec();
        const QString used = m_used >= 0 ? m_saved.at(m_used).name : QString();
        m_saved = DatasetLayouts::all();
        m_used = -1;
        for (int i = 0; i < m_saved.size(); ++i) {
            if (m_saved.at(i).name == used)
                m_used = i;
        }
        const DatasetLayout now = layoutNow();
        showChoice();
        showLayout(now);
    });
    connect(m_layoutCombo, &QComboBox::activated, this, [this] { useSaved(m_layoutCombo->currentData().toInt()); });
    connect(m_table, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
        if (m_filling || item->column() != Name)
            return;
        setName(item->row(), item->text().simplified(), Origin::Typed, QString());
        showRemember();
    });
    connect(m_guess, &QPushButton::clicked, this, [this] { guessNames(); });
    connect(m_emptyCombo, &QComboBox::activated, this, [this] { showRemember(); });
    connect(m_seriesCombo, &QComboBox::activated, this, [this] { showRemember(); });
    connect(m_take, &QPushButton::clicked, this, [this] { takeWords(); });
    connect(m_words, &QLineEdit::returnPressed, this, [this] { takeWords(); });
    connect(m_words, &QLineEdit::textChanged, this, [this](const QString &text) {
        // Enter in this line fills in and does not open the dataset.
        m_take->setDefault(!text.isEmpty());
        m_openButton->setDefault(text.isEmpty());
    });

    connect(m_sourceCombo, &QComboBox::activated, this,
            [this](int index) {
                choose(index, QString());
                useSaved(DatasetLayouts::best(m_saved, m_here, m_dataset.schema));
            });
    connect(m_versionCombo, &QComboBox::activated, this,
            [this] {
                const DatasetLayout now = layoutNow();
                choose(m_shown, m_versionCombo->currentData().toString());
                DatasetLayout then = now;
                then.version = m_dataset.version;
                showLayout(then);
            });
}

DatasetSummaryDialog::~DatasetSummaryDialog()
{
    stopWork();
}

QString DatasetSummaryDialog::sourceTitle(const DatasetSource &source)
{
    const IDatasetFormat *format = FormatRegistry::formatById(source.formatId);
    QString title = format ? format->displayName() : source.formatId;
    if (!source.name.isEmpty())
        title += QStringLiteral(" \u2014 ") + source.name;
    return title;
}

bool DatasetSummaryDialog::isKnown(const DatasetSource &source) const
{
    return source.custom && std::any_of(m_saved.cbegin(), m_saved.cend(), [&](const DatasetLayout &one) { return one.custom && *one.custom == *source.custom; });
}

bool DatasetSummaryDialog::opensAtOnce() const
{
    return m_used >= 0 && m_saved.at(m_used).atOnce && DatasetLayouts::fitsExactly(m_saved.at(m_used), m_here, m_dataset, m_report);
}

bool DatasetSummaryDialog::setUpFormat()
{
    const DatasetSource &now = m_found.sources.at(m_shown);
    const bool own = now.formatId == CustomFormats::formatId();
    CustomFormatDialog dialog(m_found.scan, own ? now : DatasetSource(), isVisible() ? this : parentWidget());
    if (!dialog.readFirst() || dialog.exec() != QDialog::Accepted)
        return false;
    const DatasetSource chosen = dialog.source();
    if (own) {
        m_found.sources[m_shown] = chosen;
    } else {
        m_found.sources.prepend(chosen);
        ++m_shown;
        const QSignalBlocker blocker(m_sourceCombo);
        m_sourceCombo->insertItem(0, sourceTitle(chosen));
    }
    const int at = own ? m_shown : 0;
    if (!isVisible()) {
        m_shown = at;
        return true;
    }
    choose(at, QString());
    useSaved(DatasetLayouts::best(m_saved, m_here, m_dataset.schema));
    return true;
}

bool DatasetSummaryDialog::readFirst()
{
    m_saved = DatasetLayouts::all();
    // One that came with the dataset counts as if it were saved here; it is offered to be.
    if (const std::optional<DatasetLayout> beside = DatasetLayouts::besideOf(m_found.scan->root());
        beside && std::none_of(m_saved.cbegin(), m_saved.cend(), [&](const DatasetLayout &one) { return one.custom == beside->custom && one.format == beside->format && one.classNames == beside->classNames; })) {
        m_given = beside;
        m_given->atOnce = false;    // this window comes first, once
    }
    // Label files of an unknown kind: first how they are to be read, with images to see it on.
    const DatasetSource &first = m_found.sources.at(m_shown);
    if (first.formatId == CustomFormats::formatId() && !isKnown(first) && !(m_given && m_given->custom && first.custom && *m_given->custom == *first.custom) && !setUpFormat())
        return false;
    if (!read(m_shown, QString()))
        return false;
    m_readWith = m_found.sources.at(m_shown).choices;
    if (m_given)
        m_saved.append(*m_given);
    showChoice();
    useSaved(DatasetLayouts::best(m_saved, m_here, m_dataset.schema));
    // As large as what is to be seen, and the screen.
    const QSize room = (screen() ? screen() : QApplication::primaryScreen())->availableSize();
    const bool asks = !m_table->isHidden();
    resize(std::min(room.width() - 80, asks ? 860 : 640), std::min(room.height() - 90, asks ? 860 : 560));
    return true;
}

// Reads into this dialog. False, changing nothing, when the user cancelled.
bool DatasetSummaryDialog::read(int source, const QString &version)
{
    const IDatasetFormat *format = FormatRegistry::formatById(m_found.sources.at(source).formatId);
    if (!format)
        return false;
    ImportedDataset dataset;
    IoReport report;
    QVector<LayoutAdvice::SeriesChoice> series;
    bool cancelled = false;
    ProgressRunner::run(parentWidget() && !isVisible() ? parentWidget() : this, tr("Reading the dataset"),
                        tr("Reading %1 of %2..."), [&](const ProgressRunner::Progress &progress) {
                            ImportOptions options =
                                DatasetDetector::optionsFor(m_found, m_found.sources.at(source), version);
                            options.progress = [&](int done, int total) {
                                const bool go = progress(done, total);
                                cancelled = cancelled || !go;
                                return go;
                            };
                            report = format->importDataset(options, &dataset);
                            if (report.ok && !cancelled)
                                series = LayoutAdvice::recordingChoices(dataset);
                        });
    if (cancelled)
        return false;
    m_dataset = dataset;
    m_report = report;
    m_shown = source;
    m_series = series;
    m_here = DatasetLayouts::describe(m_found, m_found.sources.at(source), m_dataset);
    return true;
}

void DatasetSummaryDialog::choose(int source, const QString &version)
{
    const bool same = source == m_shown;
    if (read(source, version)) {
        m_readWith = m_found.sources.at(m_shown).choices;
    } else if (same) {
        m_found.sources[m_shown].choices = m_readWith;
    }
    showChoice();   // when cancelled, this puts the boxes back to what is shown
}

QVector<ImportChoice> DatasetSummaryDialog::offersNow() const
{
    QVector<ImportChoice> now = m_found.sources.at(m_shown).choices;
    for (ImportChoice &one : now) {
        if (!one.several) {
            if (const auto *box = m_offers->findChild<QComboBox *>(one.id))
                one.chosen = {box->currentData().toString()};
            continue;
        }
        one.chosen.clear();
        for (const QString &value : std::as_const(one.values)) {
            const auto *tick = m_offers->findChild<QCheckBox *>(one.id + QLatin1Char('/') + value);
            if (tick && tick->isChecked())
                one.chosen << value;
        }
    }
    return now;
}

bool DatasetSummaryDialog::offersChanged() const
{
    const QVector<ImportChoice> now = offersNow();
    for (int i = 0; i < now.size(); ++i) {
        if (i < m_readWith.size() && now.at(i).chosen != m_readWith.at(i).chosen)
            return true;
    }
    return false;
}

void DatasetSummaryDialog::showOffers()
{
    m_readAgain->setParent(this);
    m_readAgain->hide();
    qDeleteAll(m_offers->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly));
    delete m_offers->layout();
    const QVector<ImportChoice> &offers = m_found.sources.at(m_shown).choices;
    m_form->setRowVisible(m_offers, !offers.isEmpty());
    if (offers.isEmpty())
        return;
    auto *form = new QFormLayout(m_offers);
    form->setContentsMargins(0, 0, 0, 0);
    const auto changed = [this] {
        const bool pending = offersChanged();
        m_readAgain->setVisible(pending);
        m_openButton->setEnabled(pending || (m_report.ok && !m_dataset.imageFileNames.isEmpty()));
    };
    for (const ImportChoice &one : offers) {
        if (!one.several) {
            auto *box = new QComboBox(m_offers);
            box->setObjectName(one.id);
            box->setToolTip(one.tip);
            for (int i = 0; i < one.values.size(); ++i)
                box->addItem(one.shown.value(i, one.values.at(i)), one.values.at(i));
            box->setCurrentIndex(std::max(0, box->findData(one.chosen.value(0))));
            connect(box, &QComboBox::activated, this, changed);
            form->addRow(one.title, box);
            continue;
        }
        auto *ticks = new QWidget(m_offers);
        auto *grid = new QGridLayout(ticks);
        grid->setContentsMargins(0, 0, 0, 0);
        for (int i = 0; i < one.values.size(); ++i) {
            auto *tick = new QCheckBox(one.shown.value(i, one.values.at(i)), ticks);
            tick->setObjectName(one.id + QLatin1Char('/') + one.values.at(i));
            tick->setToolTip(one.tip);
            tick->setChecked(one.has(one.values.at(i)));
            connect(tick, &QCheckBox::toggled, this, changed);
            grid->addWidget(tick, i / 3, i % 3);
        }
        form->addRow(one.title, ticks);
    }
    form->addRow(QString(), m_readAgain);
}

void DatasetSummaryDialog::showChoice()
{
    showOffers();
    const QSignalBlocker sourceBlocker(m_sourceCombo);
    m_format->setText(m_found.sources.at(m_shown).formatId == CustomFormats::formatId() ? tr("Fields...") : tr("Custom Format..."));
    m_format->setToolTip(tr("When the type is wrong: say yourself what each field of the label files means"));
    m_sourceCombo->setCurrentIndex(m_shown);
    m_sourceCombo->setEnabled(m_sourceCombo->count() > 1);

    // The part of the names that all versions share says nothing.
    m_versionCombo->clear();
    const QStringList &versions = m_dataset.versions;
    QString shared;
    if (versions.size() > 1) {
        shared = DatasetPath::folderOf(versions.first());
        while (!shared.isEmpty() && !std::all_of(versions.begin(), versions.end(), [&](const QString &v) {
            return v == QLatin1String("*") || v.startsWith(shared + QLatin1Char('/'));
        })) {
            shared = DatasetPath::folderOf(shared);
        }
    }
    for (const QString &version : versions) {
        const QString shown = shared.isEmpty() ? version : version.mid(shared.size() + 1);
        m_versionCombo->addItem(version == QLatin1String("*") ? tr("All of them")
                                : version == QLatin1String(".") ? tr("The ones beside the labels")
                                : shown.isEmpty()             ? tr("(main folder)")
                                                              : shown,
                                version);
    }
    m_versionCombo->setCurrentIndex(int(versions.indexOf(m_dataset.version)));
    m_versionLabel->setVisible(versions.size() > 1);
    m_versionCombo->setVisible(versions.size() > 1);

    m_openButton->setEnabled(m_report.ok && !m_dataset.imageFileNames.isEmpty());
    if (!m_report.ok) {
        for (QLabel *label : {m_images, m_labels, m_classes})
            label->setText(QStringLiteral("\u2014"));
        m_notes->setPlainText(m_report.error);
        return;
    }

    QMap<DatasetPart, int> parts;
    for (DatasetPart part : std::as_const(m_dataset.parts))
        ++parts[part];
    QString images = number(int(m_dataset.imageFileNames.size()));
    if (!parts.isEmpty()) {
        QStringList list;
        for (const auto &[part, name] : {std::pair{DatasetPart::Train, tr("training")},
                                         std::pair{DatasetPart::Val, tr("validation")},
                                         std::pair{DatasetPart::Test, tr("test")}}) {
            if (parts.value(part) > 0)
                list << QStringLiteral("%1 %2").arg(number(parts.value(part)), name);
        }
        images += QStringLiteral(" (%1)").arg(list.join(QStringLiteral(", ")));
    }
    m_images->setText(images);

    QMap<ShapeType, int> kinds;
    QHash<int, int> uses;
    QHash<int, int> imageUses;
    int texts = 0;
    int withClasses = 0;
    int objects = 0;
    int shapes = 0;
    for (const FrameAnnotations &frame : std::as_const(m_dataset.byFileName)) {
        for (const AnnoShape &shape : frame.shapes())
            ++kinds[shape.type()];
        // One in several pieces, such as a car behind a pole, is one object.
        for (const ImageObject &object : ImageObject::of(frame.shapes())) {
            ++uses[object.first().labelId()];
            ++objects;
        }
        shapes += int(frame.shapes().size());
        for (int id : frame.imageClasses())
            ++imageUses[id];
        withClasses += frame.imageClasses().isEmpty() ? 0 : 1;
        texts += int(frame.texts().size());
    }
    QStringList labels;
    for (const auto &[type, name] : {std::pair{ShapeType::Rect, tr("boxes")},
                                     std::pair{ShapeType::Polygon, tr("polygons")},
                                     std::pair{ShapeType::Polyline, tr("lines")},
                                     std::pair{ShapeType::Skeleton, tr("skeletons")},
                                     std::pair{ShapeType::Keypoint, tr("points")}}) {
        if (kinds.value(type) > 0)
            labels << QStringLiteral("%1 %2").arg(number(kinds.value(type)), name);
    }
    if (objects < shapes)
        labels.prepend(tr("%1 objects in").arg(number(objects)) + QLatin1Char(' ') + labels.takeFirst());
    if (withClasses > 0)
        labels << tr("%1 images with a class").arg(number(withClasses));
    if (texts > 0)
        labels << tr("%1 captions").arg(number(texts));
    m_labels->setText(labels.isEmpty() ? tr("None") : labels.join(QStringLiteral(", ")));

    QStringList classes;
    if (!m_dataset.schema.classes().isEmpty()) {
        int used = 0;
        for (int n : std::as_const(uses))
            used += n > 0 ? 1 : 0;
        const int all = int(m_dataset.schema.classes().size());
        classes << (used == all ? tr("%1: %2").arg(number(all), topClasses(m_dataset.schema, uses))
                                : tr("%1, of which %2 in use: %3")
                                      .arg(number(all), number(used), topClasses(m_dataset.schema, uses)));
    }
    if (!m_dataset.imageClasses.schema.classes().isEmpty()) {
        classes << tr("%1 for whole images: %2")
                       .arg(number(int(m_dataset.imageClasses.schema.classes().size())),
                            topClasses(m_dataset.imageClasses.schema, imageUses));
    }
    m_classes->setText(classes.isEmpty() ? tr("None") : classes.join(QLatin1Char('\n')));

    QStringList notes = m_report.warnings + m_report.notes;
    for (const QString &one : m_report.problems.mid(0, 300))
        notes << one;
    if (m_report.problems.size() > 300)
        notes << tr("... and %1 more files").arg(number(int(m_report.problems.size()) - 300));
    if (m_found.scan->isPartial())
        notes.prepend(tr("The labels were found beside the folder you opened."));
    if (m_report.shapes > 0 && !m_dataset.emptyLabels.isEmpty()) {
        notes << tr("%1 images have a label file with nothing in it. Say above what that means: only images that are known to be empty "
                    "teach a model that nothing is there.").arg(number(int(m_dataset.emptyLabels.size())));
    }
    if (m_report.shapes > 0) {
        notes << tr("Images with labels will be marked \"boxes complete\", because a dataset normally "
                    "labels every object.");
    }
    notes << tr("Your dataset is only read. Changes are kept in a PicAnnotate project when you save.");
    m_notes->setPlainText(QStringLiteral("\u2022 ") + notes.join(QStringLiteral("\n\u2022 ")));
}

// ---- what the dataset does not say itself ----------------------------------------------

void DatasetSummaryDialog::useSaved(int index)
{
    m_used = index;
    DatasetLayout layout = index >= 0 ? m_saved.at(index) : m_here;
    if (index >= 0 && !layout.version.isEmpty() && layout.version != m_dataset.version && m_dataset.versions.contains(layout.version))
        read(m_shown, layout.version);    // when cancelled, it stays with the images that were read
    layout.version = m_dataset.version;
    showChoice();
    showLayout(layout);
    m_start = layoutNow();
    showRemember();
    if (index < 0)
        readTexts();
}

void DatasetSummaryDialog::showLayout(const DatasetLayout &layout)
{
    stopWork();
    m_filling = true;
    m_said->clear();
    m_said->hide();

    m_layoutCombo->clear();
    m_layoutCombo->addItem(m_here.custom ? tr("None: this format is new") : DatasetLayouts::leavesOpen(m_dataset) ? tr("None: this layout is new") : tr("None needed"), -1);
    for (int i = 0; i < m_saved.size(); ++i) {
        const DatasetLayouts::Fit fit = DatasetLayouts::fit(m_saved.at(i), m_here, m_dataset.schema);
        if (fit != DatasetLayouts::Fit::No || i == m_used)
            m_layoutCombo->addItem(fit == DatasetLayouts::Fit::Yes ? m_saved.at(i).name : tr("%1 (may fit)").arg(m_saved.at(i).name), i);
    }
    m_layoutCombo->setCurrentIndex(std::max(0, m_layoutCombo->findData(m_used)));
    m_layoutCombo->setEnabled(m_layoutCombo->count() > 1);

    // ---- classes
    const QVector<LabelClass> classes = m_dataset.schema.classes();
    const bool open = std::any_of(classes.begin(), classes.end(), [](const LabelClass &label) { return DatasetLayouts::isNumbered(label.name); });
    const bool asks = m_report.ok && !classes.isEmpty() && (open || !layout.classNames.isEmpty());
    m_table->setVisible(asks);
    m_guess->setVisible(asks && open);
    m_classes->setVisible(!asks);
    QHash<int, int> uses;
    for (const FrameAnnotations &frame : std::as_const(m_dataset.byFileName)) {
        for (const AnnoShape &shape : frame.shapes())
            ++uses[shape.labelId()];
    }
    m_table->setRowCount(asks ? int(classes.size()) : 0);
    for (int row = 0; row < m_table->rowCount(); ++row) {
        const LabelClass &label = classes.at(row);
        QString found = label.name;
        if (found.startsWith(QLatin1String("class_")))
            found = found.mid(6);
        auto *first = new QTableWidgetItem(found);
        first->setFlags(Qt::ItemIsEnabled);
        first->setTextAlignment(Qt::AlignCenter);
        first->setData(kClassRole, label.id);
        first->setData(Qt::UserRole, label.name);
        m_table->setItem(row, Number, first);
        m_table->setItem(row, Name, new QTableWidgetItem);
        auto *count = new QTableWidgetItem(number(uses.value(label.id)));
        count->setFlags(Qt::ItemIsEnabled);
        count->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_table->setItem(row, Objects, count);
        auto *examples = new QTableWidgetItem;
        examples->setFlags(Qt::ItemIsEnabled);
        m_table->setItem(row, Examples, examples);
        const QString name = layout.classNames.value(label.name);
        setName(row, name.isEmpty() && !DatasetLayouts::isNumbered(label.name) ? label.name : name, Origin::Found, QString());
    }

    // Room for five classes; more are scrolled to.
    m_table->setFixedHeight(m_table->horizontalHeader()->sizeHint().height() + std::clamp(m_table->rowCount(), 1, 5) * (kExampleSize + 6) + 8);

    // ---- empty label files, recordings
    m_emptyCombo->setCurrentIndex(layout.emptyIsNothing ? 1 : 0);
    m_form->setRowVisible(m_emptyCombo, m_report.ok && !m_dataset.emptyLabels.isEmpty());
    m_seriesCombo->clear();
    for (int i = 0; i < m_series.size(); ++i) {
        const LayoutAdvice::SeriesChoice &choice = m_series.at(i);
        const QString count = choice.recordings == 1 ? tr("1 recording") : tr("%1 recordings").arg(number(choice.recordings));
        QString text;
        switch (choice.rule.kind) {
        case SeriesRule::Kind::Automatic: text = choice.recordings * 2 > m_dataset.imageFileNames.size() ? tr("As the names say: hardly any image belongs to another") : tr("As the names say: %1").arg(count); break;
        case SeriesRule::Kind::Folder: text = tr("Each folder like \"%1\": %2").arg(choice.example, count); break;
        case SeriesRule::Kind::Name: text = tr("Names like \"%1\", # counts: %2").arg(choice.example, count); break;
        case SeriesRule::Kind::Alone: text = tr("None: every image is a photo of its own"); break;
        }
        m_seriesCombo->addItem(text, i);
        if (choice.rule == layout.series)
            m_seriesCombo->setCurrentIndex(i);
    }
    m_form->setRowVisible(m_seriesCombo, m_report.ok && m_series.size() > 2 && m_report.shapes > 0);
    const bool words = asks || m_dataset.versions.size() > 1 || !m_dataset.emptyLabels.isEmpty();
    m_form->setRowVisible(m_form->rowCount() - 2, m_report.ok && words);
    m_filling = false;
    if (asks)
        showExamples();
}

DatasetLayout DatasetSummaryDialog::layoutNow() const
{
    DatasetLayout layout = m_here;
    layout.name = m_name->text().simplified();
    if (m_dataset.versions.size() > 1)
        layout.version = m_dataset.version;
    for (int row = 0; row < m_table->rowCount(); ++row) {
        const QString found = m_table->item(row, Number)->data(Qt::UserRole).toString();
        const QString name = m_table->item(row, Name)->text().simplified();
        if (!name.isEmpty() && name != found)
            layout.classNames.insert(found, name);
    }
    // What the saved one knows of classes that are not in this folder stays known.
    if (m_used >= 0) {
        const QMap<QString, QString> known = m_saved.at(m_used).classNames;
        for (auto it = known.constBegin(); it != known.constEnd(); ++it) {
            if (!layout.classNames.contains(it.key()) && !m_dataset.schema.findClassByName(it.key()))
                layout.classNames.insert(it.key(), it.value());
        }
    }
    if (m_used >= 0) {
        layout.atOnce = m_saved.at(m_used).atOnce;
        layout.classes = m_saved.at(m_used).classes + layout.classes;
        layout.classes.removeDuplicates();
        layout.classes.sort();
    }
    layout.emptyIsNothing = m_emptyCombo->currentData().toBool();
    const int series = m_seriesCombo->currentData().toInt();
    layout.series = series >= 0 && series < m_series.size() ? m_series.at(series).rule : SeriesRule();
    return layout;
}

ImportedDataset DatasetSummaryDialog::dataset() const
{
    ImportedDataset dataset = m_dataset;
    DatasetLayouts::apply(layoutNow(), &dataset);
    return dataset;
}

// New layouts are offered to be remembered; of one that is, only changes.
void DatasetSummaryDialog::showRemember()
{
    const auto same = [](DatasetLayout a, const DatasetLayout &b) { a.name = b.name; return a == b; };
    const bool changed = !same(layoutNow(), m_start);
    const bool given = m_used >= 0 && m_given && m_saved.at(m_used) == *m_given;
    const bool isNew = given || (m_used < 0 && (m_here.custom || DatasetLayouts::leavesOpen(m_dataset)));
    const bool offered = m_report.ok && (isNew || changed);
    const int about = offered ? m_used + 1 : -1;
    if (offered && about != m_offered) {
        m_remember->setChecked(isNew);
        m_beside->setChecked(m_here.custom.has_value());
        m_atOnce->setChecked(m_used >= 0 && m_saved.at(m_used).atOnce);
        m_name->setText(m_used >= 0 ? m_saved.at(m_used).name : m_here.name);
    }
    m_offered = about;
    m_remember->setText(m_used >= 0 && !given ? tr("Keep the changes in the configuration") : tr("Remember this as a configuration:"));
    m_remember->setToolTip(tr("The next folder that is laid out like this one is then read in the same way."));
    m_remember->setVisible(offered);
    m_name->setVisible(offered);
    m_beside->setVisible(offered && m_here.custom && !given);
    m_atOnce->setVisible(offered);
    m_beside->setEnabled(m_remember->isChecked());
    m_atOnce->setEnabled(m_remember->isChecked());
}

void DatasetSummaryDialog::accept()
{
    // Something else was chosen since it was read.
    if (offersChanged()) {
        const DatasetLayout now = layoutNow();
        m_found.sources[m_shown].choices = offersNow();
        choose(m_shown, m_dataset.version);
        showLayout(now);
        if (offersChanged() || !m_report.ok || m_dataset.imageFileNames.isEmpty())
            return;
    }
    if (m_offered >= 0 && m_remember->isChecked()) {
        DatasetLayout layout = layoutNow();
        layout.atOnce = m_atOnce->isChecked();
        QString error;
        const bool other = m_used < 0 || layout.name.compare(m_saved.at(m_used).name, Qt::CaseInsensitive) != 0;
        const bool taken = other && std::any_of(m_saved.cbegin(), m_saved.cend(), [&](const DatasetLayout &one) { return one.name.compare(layout.name, Qt::CaseInsensitive) == 0; });
        if (taken
            && QMessageBox::question(this, tr("Configuration"), tr("There is a configuration \"%1\" already. Replace it?").arg(layout.name)) != QMessageBox::Yes) {
            m_name->setFocus();
            return;
        }
        if (!DatasetLayouts::save(layout, &error)) {
            QMessageBox::warning(this, tr("Configuration"), error);
            m_name->setFocus();
            return;
        }
        // It is of use without the file beside the folder, which may be a place to read only.
        const QString beside = m_beside->isVisibleTo(this) && m_beside->isChecked() ? DatasetLayouts::besideName(m_found.scan->root()) : QString();
        if (!beside.isEmpty() && !DatasetLayouts::writeFile(layout, beside, &error)) {
            QMessageBox::information(this, tr("Configuration"), tr("The format is remembered in PicAnnotate. The file %1 could not be written: %2").arg(RemoteDisk::shown(beside), error));
        }
    }
    QDialog::accept();
}

// ---- names of classes -------------------------------------------------------------------

int DatasetSummaryDialog::rowOf(int wanted) const
{
    for (int row = 0; row < m_table->rowCount(); ++row) {
        const QString found = m_table->item(row, Number)->data(Qt::UserRole).toString();
        if (DatasetLayouts::isNumbered(found) && found.mid(found.lastIndexOf(QLatin1Char('_')) + 1).toInt() == wanted)
            return row;
    }
    return -1;
}

void DatasetSummaryDialog::setName(int row, const QString &name, Origin origin, const QString &from)
{
    const bool before = m_filling;
    m_filling = true;
    QTableWidgetItem *item = m_table->item(row, Name);
    item->setText(name);
    item->setData(kOriginRole, int(name.isEmpty() ? Origin::Found : origin));
    QFont font = m_table->font();
    font.setItalic(origin == Origin::Guess);
    item->setFont(font);
    item->setToolTip(origin == Origin::Guess  ? tr("Guessed from the pictures. Please check it.")
                     : origin == Origin::Text ? tr("From %1").arg(from)
                                              : QString());
    m_filling = before;
}

void DatasetSummaryDialog::setNames(const QMap<int, QString> &byNumber, Origin origin, const QString &from)
{
    for (auto it = byNumber.constBegin(); it != byNumber.constEnd(); ++it) {
        const int row = rowOf(it.key());
        if (row < 0)
            continue;
        // What the user typed, or a file says, is not overwritten by less.
        const QTableWidgetItem *item = m_table->item(row, Name);
        if (origin != Origin::Typed && !item->text().isEmpty() && item->data(kOriginRole).toInt() != int(Origin::Guess))
            continue;
        setName(row, it.value(), origin, from);
    }
    showRemember();
}

void DatasetSummaryDialog::say(const QString &text)
{
    m_said->setText(text);
    m_said->setVisible(!text.isEmpty());
}

void DatasetSummaryDialog::stopWork()
{
    *m_stop = true;
    m_stop = std::make_shared<std::atomic_bool>(false);
}

void DatasetSummaryDialog::inBackground(const std::function<void(const std::shared_ptr<std::atomic_bool> &)> &work, const std::function<void()> &done)
{
    const auto stop = m_stop;
    const QPointer<DatasetSummaryDialog> self(this);
    QThread *thread = QThread::create([work, done, stop, self] {
        work(stop);
        QMetaObject::invokeMethod(qApp, [done, stop, self] {
            if (self && !*stop)
                done();
        }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

// The largest objects of each class, from different places of the dataset.
void DatasetSummaryDialog::showExamples()
{
    struct Pick
    {
        QString image;
        QRectF box;
        int classId = 0;
        int place = 0;
    };
    QHash<QPair<int, int>, Pick> best;
    const int n = std::max(1, int(m_dataset.byFileName.size()));
    int at = 0;
    for (auto it = m_dataset.byFileName.constBegin(); it != m_dataset.byFileName.constEnd(); ++it, ++at) {
        for (const AnnoShape &shape : it->shapes()) {
            const QRectF box = shape.boundingRect();
            Pick &one = best[{shape.labelId(), int(qint64(at) * kExamples / n)}];
            if (one.image.isEmpty() || box.width() * box.height() > one.box.width() * one.box.height())
                one = {it.key(), box, shape.labelId(), at};
        }
    }
    QVector<Pick> picks(best.cbegin(), best.cend());
    if (picks.isEmpty())
        return;
    std::sort(picks.begin(), picks.end(), [](const Pick &a, const Pick &b) { return a.classId != b.classId ? a.classId < b.classId : a.place < b.place; });
    m_examples.clear();
    const QString folder = m_dataset.imageDirectory;
    const QPointer<DatasetSummaryDialog> self(this);
    const auto stop = m_stop;
    inBackground([=](const std::shared_ptr<std::atomic_bool> &) {
        for (const Pick &one : picks) {
            if (*stop)
                return;
            const QImage image = FileIO::readImage(folder + QLatin1Char('/') + one.image);
            if (image.isNull())
                continue;
            const QRectF part = Thumbnails::shownPart(one.box, image.size());
            // Dark thermal images show nothing as they are.
            QImage cut = image.copy(part.toAlignedRect()).convertToFormat(QImage::Format_RGB888);
            int low = 255, high = 0;
            for (int y = 0; y < cut.height(); ++y) {
                const uchar *line = cut.constScanLine(y);
                const auto [least, most] = std::minmax_element(line, line + cut.width() * 3);
                low = std::min(low, int(*least));
                high = std::max(high, int(*most));
            }
            if (high > low && high - low < 200) {
                for (int y = 0; y < cut.height(); ++y) {
                    uchar *line = cut.scanLine(y);
                    std::transform(line, line + cut.width() * 3, line, [low, high](uchar v) { return uchar((v - low) * 255 / (high - low)); });
                }
            }
            cut = cut.scaled(224, 224, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            QMetaObject::invokeMethod(qApp, [self, stop, cut, id = one.classId] {
                if (!self || *stop)
                    return;
                self->m_examples[id].append(cut);
                for (int row = 0; row < self->m_table->rowCount(); ++row) {
                    if (self->m_table->item(row, Number)->data(kClassRole).toInt() != id)
                        continue;
                    const QVector<QImage> images = self->m_examples.value(id);
                    const qreal ratio = self->devicePixelRatioF();
                    QPixmap strip(QSize(kExamples * (kExampleSize + 4), kExampleSize) * ratio);
                    strip.setDevicePixelRatio(ratio);
                    strip.fill(Qt::transparent);
                    QPainter painter(&strip);
                    painter.setRenderHint(QPainter::SmoothPixmapTransform);
                    for (int i = 0; i < images.size() && i < kExamples; ++i) {
                        const QSizeF size = QSizeF(images.at(i).size()).scaled(kExampleSize, kExampleSize, Qt::KeepAspectRatio);
                        painter.drawImage(QRectF(QPointF(i * (kExampleSize + 4) + (kExampleSize - size.width()) / 2, (kExampleSize - size.height()) / 2), size), images.at(i));
                    }
                    painter.end();
                    self->m_filling = true;
                    self->m_table->item(row, Examples)->setData(Qt::DecorationRole, strip);
                    self->m_filling = false;
                }
            }, Qt::QueuedConnection);
        }
    }, [] {});
}

// A readme, or a list of classes that is called or written in an unusual way.
void DatasetSummaryDialog::readTexts()
{
    if (m_table->isHidden() || !DatasetLayouts::leavesOpen(m_dataset))
        return;
    struct Read
    {
        QMap<int, QString> names;
        QString file;
        QString model;    // what was wrong with it
    };
    const auto read = std::make_shared<Read>();
    const auto scan = m_found.scan;
    const DatasetSource source = m_found.sources.at(m_shown);
    int highest = 0;
    bool zero = false;
    for (int row = 0; row < m_table->rowCount(); ++row) {
        const QString found = m_table->item(row, Number)->data(Qt::UserRole).toString();
        if (!DatasetLayouts::isNumbered(found))
            continue;
        const int number = found.mid(found.lastIndexOf(QLatin1Char('_')) + 1).toInt();
        highest = std::max(highest, number);
        zero = zero || number == 0;
    }
    const bool talker = SmallTalker::isHere();
    const QPointer<DatasetSummaryDialog> self(this);
    inBackground([=](const std::shared_ptr<std::atomic_bool> &stop) {
        // Labels count from 0. A text that counts from 1 means the same classes when it has as many.
        const auto fitting = [&](QMap<int, QString> names) {
            if (zero && !names.isEmpty() && names.firstKey() == 1 && names.lastKey() == highest + 1 && names.size() == highest + 1) {
                QMap<int, QString> from0;
                for (auto it = names.constBegin(); it != names.constEnd(); ++it)
                    from0.insert(it.key() - 1, it.value());
                return from0;
            }
            return names;
        };
        QStringList texts;
        QStringList files;
        for (const QString &path : LayoutAdvice::textFilesIn(*scan, source)) {
            QFile file(path);
            if (*stop || !file.open(QIODevice::ReadOnly))
                continue;
            const QString text = QString::fromUtf8(file.read(200000));
            const QString name = path.section(QLatin1Char('/'), -1);
            read->names = fitting(LayoutAdvice::classNamesIn(text));
            if (!read->names.isEmpty()) {
                read->file = name;
                return;
            }
            texts << text;
            files << name;
        }
        if (!talker || texts.isEmpty())
            return;
        SmallTalker model;
        for (int i = 0; i < texts.size() && i < 2; ++i) {
            // A text without words has nothing to say about classes.
            if (texts.at(i).count(QLatin1Char(' ')) < 3 || *stop)
                continue;
            QMetaObject::invokeMethod(qApp, [self, stop, name = files.at(i)] {
                if (self && !*stop)
                    self->say(tr("Reading %1 with the small language model...").arg(name));
            }, Qt::QueuedConnection);
            if (!model.load(&read->model))
                return;
            read->names = fitting(model.classNamesIn(texts.at(i), [stop] { return !*stop; }, &read->model));
            if (!read->names.isEmpty()) {
                read->file = files.at(i);
                return;
            }
        }
    }, [this, read] {
        if (read->names.isEmpty()) {
            say(QString());
            return;
        }
        setNames(read->names, Origin::Text, read->file);
        say(tr("The names come from %1. Please compare them with the examples.").arg(read->file));
    });
}

void DatasetSummaryDialog::guessNames()
{
    ClipClassifier::Config config;
    QString error;
    if (!ClipClassifier::resolveConfig(&config, &error)) {
        say(error);
        return;
    }
    QVector<QPair<int, QVector<QImage>>> wanted;
    for (int row = 0; row < m_table->rowCount(); ++row) {
        const QTableWidgetItem *first = m_table->item(row, Number);
        const QVector<QImage> images = m_examples.value(first->data(kClassRole).toInt());
        if (m_table->item(row, Name)->text().isEmpty() && !images.isEmpty())
            wanted.append({row, images});
    }
    if (wanted.isEmpty()) {
        say(tr("Every class with an example has a name."));
        return;
    }
    say(tr("Looking at the examples..."));
    m_guess->setEnabled(false);
    struct Guessed
    {
        QMap<int, QString> byRow;
        QString error;
    };
    const auto guessed = std::make_shared<Guessed>();
    const QPointer<QPushButton> button(m_guess);
    inBackground([=](const std::shared_ptr<std::atomic_bool> &stop) {
        ClipClassifier clip;
        QVector<ClipClassifier::Candidate> things;
        for (const QString &thing : everydayThings())
            things.append({int(things.size()), thing});
        if (clip.load(config, &guessed->error) && clip.setCandidates(things, &guessed->error)) {
            for (const auto &[row, images] : wanted) {
                QVector<double> sums(things.size(), 0.0);
                for (const QImage &image : images) {
                    if (*stop)
                        break;
                    const QImage bgr = image.convertToFormat(QImage::Format_BGR888);
                    const cv::Mat mat(bgr.height(), bgr.width(), CV_8UC3, const_cast<uchar *>(bgr.constBits()), size_t(bgr.bytesPerLine()));
                    for (const ClipClassifier::Score &score : clip.classifyCrop(mat.clone(), &guessed->error))
                        sums[score.labelId] += score.probability;
                }
                const auto top = std::max_element(sums.cbegin(), sums.cend());
                if (*top > 0.0)
                    guessed->byRow.insert(row, things.at(int(top - sums.cbegin())).name);
            }
        }
        QMetaObject::invokeMethod(qApp, [button] {
            if (button)
                button->setEnabled(true);
        }, Qt::QueuedConnection);
    }, [this, guessed] {
        for (auto it = guessed->byRow.constBegin(); it != guessed->byRow.constEnd(); ++it) {
            if (it.key() < m_table->rowCount() && m_table->item(it.key(), Name)->text().isEmpty())
                setName(it.key(), it.value(), Origin::Guess, QString());
        }
        showRemember();
        say(guessed->byRow.isEmpty() ? guessed->error : tr("Names in slanted letters are guesses from the pictures. Please check each of them."));
    });
}

void DatasetSummaryDialog::takeWords()
{
    const QString words = m_words->text().trimmed();
    if (words.isEmpty())
        return;
    const QString folder = m_found.sources.at(m_shown).files.value(0).section(QLatin1Char('/'), -1);
    const LayoutAdvice::Wish wish = LayoutAdvice::understood(words, m_dataset.versions, folder, m_series);
    QStringList taken;
    if (!wish.version.isEmpty() && wish.version != m_dataset.version) {
        DatasetLayout then = layoutNow();
        choose(m_shown, wish.version);
        then.version = m_dataset.version;
        showLayout(then);
    }
    if (!wish.version.isEmpty())
        taken << tr("images: %1").arg(m_versionCombo->currentText());
    if (wish.emptyIsNothing) {
        m_emptyCombo->setCurrentIndex(*wish.emptyIsNothing ? 1 : 0);
        taken << tr("empty label files: %1").arg(*wish.emptyIsNothing ? tr("nothing is there") : tr("not labelled yet"));
    }
    if (wish.series) {
        for (int i = 0; i < m_series.size(); ++i) {
            if (m_series.at(i).rule == *wish.series)
                m_seriesCombo->setCurrentIndex(i);
        }
        taken << tr("recordings: %1").arg(m_seriesCombo->currentText());
    }
    QStringList unknown;
    const auto takeNames = [this](const QMap<int, QString> &names, QStringList *takenNow, QStringList *unknownNow) {
        for (auto it = names.constBegin(); it != names.constEnd(); ++it)
            *(rowOf(it.key()) >= 0 ? takenNow : unknownNow) << tr("%1 is %2").arg(it.key()).arg(it.value());
        setNames(names, Origin::Typed, QString());
    };
    takeNames(wish.classNames, &taken, &unknown);
    const auto tell = [this](const QStringList &all, const QStringList &unknownOnes) {
        QStringList lines;
        if (!all.isEmpty())
            lines << tr("Understood: %1.").arg(all.join(QStringLiteral("; ")));
        if (!unknownOnes.isEmpty())
            lines << tr("Not in this dataset: %1.").arg(unknownOnes.join(QStringLiteral("; ")));
        if (lines.isEmpty())
            lines << tr("Nothing of this was understood. Write it like the example, or use the fields above.");
        say(lines.join(QLatin1Char(' ')));
        showRemember();
    };
    tell(taken, unknown);
    // Class names in words that the rules do not know.
    static const QRegularExpression figure(QStringLiteral("\\d|\\b(?:zero|one|two|three|four|five|six|seven|eight|nine)\\b"));
    if (!wish.classNames.isEmpty() || m_table->isHidden() || !words.contains(figure) || !SmallTalker::isHere())
        return;
    say(tr("Asking the small language model..."));
    const auto names = std::make_shared<QMap<int, QString>>();
    inBackground([=](const std::shared_ptr<std::atomic_bool> &stop) {
        SmallTalker model;
        QString error;
        if (model.load(&error))
            *names = model.classNamesIn(words, [stop] { return !*stop; }, &error);
    }, [=, this] {
        QStringList all = taken, others = unknown;
        takeNames(*names, &all, &others);
        tell(all, others);
    });
}
