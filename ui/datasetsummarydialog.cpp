#include "datasetsummarydialog.h"

#include "../io/formatregistry.h"
#include "progressrunner.h"
#include "../remote/remotedisk.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFormLayout>
#include <QLabel>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>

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

} // namespace

DatasetSummaryDialog::DatasetSummaryDialog(const DatasetDetector::Result &found, int first,
                                           const QString &openText, QWidget *parent)
    : QDialog(parent)
    , m_found(found)
    , m_shown(first)
    , m_sourceCombo(new QComboBox(this))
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

    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->addRow(tr("Folder:"), folder);
    form->addRow(tr("Type:"), m_sourceCombo);
    form->addRow(m_versionLabel, m_versionCombo);
    form->addRow(tr("Images:"), m_images);
    form->addRow(tr("Labels:"), m_labels);
    form->addRow(tr("Classes:"), m_classes);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_openButton = buttons->button(QDialogButtonBox::Ok);
    m_openButton->setText(openText);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(new QLabel(tr("Notes:"), this));
    layout->addWidget(m_notes);
    layout->addWidget(buttons);
    resize(600, 420);

    connect(m_sourceCombo, &QComboBox::activated, this,
            [this](int index) { choose(index, QString()); });
    connect(m_versionCombo, &QComboBox::activated, this,
            [this] { choose(m_shown, m_versionCombo->currentData().toString()); });
}

QString DatasetSummaryDialog::sourceTitle(const DatasetSource &source)
{
    const IDatasetFormat *format = FormatRegistry::formatById(source.formatId);
    QString title = format ? format->displayName() : source.formatId;
    if (!source.name.isEmpty())
        title += QStringLiteral(" \u2014 ") + source.name;
    return title;
}

bool DatasetSummaryDialog::readFirst()
{
    if (!read(m_shown, QString()))
        return false;
    showChoice();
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
                        });
    if (cancelled)
        return false;
    m_dataset = dataset;
    m_report = report;
    m_shown = source;
    return true;
}

void DatasetSummaryDialog::choose(int source, const QString &version)
{
    read(source, version);
    showChoice();   // when cancelled, this puts the boxes back to what is shown
}

void DatasetSummaryDialog::showChoice()
{
    const QSignalBlocker sourceBlocker(m_sourceCombo);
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
    for (const FrameAnnotations &frame : std::as_const(m_dataset.byFileName)) {
        for (const AnnoShape &shape : frame.shapes()) {
            ++kinds[shape.type()];
            ++uses[shape.labelId()];
        }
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

    QStringList notes = m_report.warnings;
    if (m_found.scan->isPartial())
        notes.prepend(tr("The labels were found beside the folder you opened."));
    if (m_report.shapes > 0) {
        notes << tr("Images with labels will be marked \"boxes complete\", because a dataset normally "
                    "labels every object.");
    }
    notes << tr("Your dataset is only read. Changes are kept in a PicAnnotate project when you save.");
    m_notes->setPlainText(QStringLiteral("\u2022 ") + notes.join(QStringLiteral("\n\u2022 ")));
}
