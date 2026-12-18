#include "exportdatasetdialog.h"

#include "../io/formatregistry.h"
#include "../io/vlmformat.h"
#include "recentpaths.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QSettings>
#include <QSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

ExportDatasetDialog::ExportDatasetDialog(bool videoSource, QWidget *parent)
    : QDialog(parent)
    , m_videoSource(videoSource)
    , m_formatCombo(new QComboBox(this))
    , m_formatDescription(new QLabel(this))
    , m_taskCombo(new QComboBox(this))
    , m_outputEdit(new QLineEdit(this))
    , m_browseButton(new QPushButton(QStringLiteral("Browse..."), this))
    , m_copyImagesCheck(new QCheckBox(QStringLiteral("Copy image files into the dataset"), this))
    , m_emptyFramesCombo(new QComboBox(this))
    , m_valSplitSpin(new QDoubleSpinBox(this))
    , m_testSplitSpin(new QDoubleSpinBox(this))
    , m_vlmBox(new QGroupBox(QStringLiteral("Samples to write"), this))
    , m_vlmDetectAll(new QCheckBox(QStringLiteral("Detect all classes in one prompt"), this))
    , m_vlmDetectClass(new QCheckBox(QStringLiteral("Detect one class per prompt"), this))
    , m_vlmAbsent(new QSpinBox(this))
    , m_vlmSegment(new QCheckBox(QStringLiteral("Segmentation (polygons)"), this))
    , m_vlmKeypoints(new QCheckBox(QStringLiteral("Keypoints and points"), this))
    , m_vlmCaptions(new QCheckBox(QStringLiteral("Captions"), this))
    , m_vlmQuestions(new QCheckBox(QStringLiteral("Questions and answers"), this))
    , m_vlmOcr(new QCheckBox(QStringLiteral("Text in image (OCR)"), this))
    , m_vlmRegionText(new QCheckBox(QStringLiteral("Text on shapes (phrases, words in them)"), this))
    , m_vlmScript(new QCheckBox(QStringLiteral("Write a starter training script"), this))
    , m_vlmNote(new QLabel(this))
{
    setWindowTitle(QStringLiteral("Export Dataset"));

    for (const IDatasetFormat *format : FormatRegistry::exportFormats())
        m_formatCombo->addItem(format->displayName(), format->id());

    m_formatDescription->setWordWrap(true);
    m_formatDescription->setStyleSheet(QStringLiteral("color: gray;"));

    m_copyImagesCheck->setChecked(true);
    m_emptyFramesCombo->addItem(QStringLiteral("Leave out"),
                                static_cast<int>(ExportOptions::EmptyFrames::Skip));
    m_emptyFramesCombo->addItem(QStringLiteral("Include frames marked Done"),
                                static_cast<int>(ExportOptions::EmptyFrames::ReviewedOnly));
    m_emptyFramesCombo->addItem(QStringLiteral("Include every frame"),
                                static_cast<int>(ExportOptions::EmptyFrames::All));
    m_emptyFramesCombo->setToolTip(
        QStringLiteral("Frames with no shapes become background samples (an image with no "
                       "objects). Only frames marked Done (Annotate > Mark Frame Done) are "
                       "known to be empty; \"every frame\" also includes frames nobody has "
                       "annotated yet."));

    const QString splitTip = QStringLiteral(
        "Fraction of the exported frames held out. Frames are shuffled with a fixed seed, so "
        "exporting again gives the same split. Video frames move in two-second runs, so "
        "near-identical neighbours never land on both sides.");
    for (QDoubleSpinBox *spin : {m_valSplitSpin, m_testSplitSpin}) {
        spin->setRange(0.0, 0.5);
        spin->setSingleStep(0.05);
        spin->setDecimals(2);
        spin->setValue(0.0);
        spin->setToolTip(splitTip);
    }

    auto *outputRow = new QHBoxLayout;
    outputRow->addWidget(m_outputEdit);
    outputRow->addWidget(m_browseButton);

    auto *form = new QFormLayout;
    form->addRow(QStringLiteral("Format:"), m_formatCombo);
    form->addRow(QString(), m_formatDescription);
    m_taskLabel = new QLabel(QStringLiteral("Task:"), this);
    form->addRow(m_taskLabel, m_taskCombo);
    form->addRow(QStringLiteral("Output folder:"), outputRow);
    form->addRow(QStringLiteral("Validation split:"), m_valSplitSpin);
    form->addRow(QStringLiteral("Test split:"), m_testSplitSpin);
    m_emptyFramesLabel = new QLabel(QStringLiteral("Frames with no shapes:"), this);
    form->addRow(m_emptyFramesLabel, m_emptyFramesCombo);

    // ---- PaliGemma / Gemma 4 sample choices -------------------------------------
    m_vlmAbsent->setRange(0, 5);
    m_vlmAbsent->setPrefix(QStringLiteral("+ "));
    m_vlmAbsent->setSuffix(QStringLiteral(" absent class(es) per image"));
    m_vlmAbsent->setToolTip(QStringLiteral("Also ask, on each image, for classes that are not on "
                                           "it, answered with nothing, so the model learns to "
                                           "say \"none\"."));
    m_vlmDetectAll->setToolTip(QStringLiteral("\"detect car ; bus ; person\" on every image. Frames "
                                              "marked Done with nothing on them become \"nothing "
                                              "here\" samples."));
    m_vlmRegionText->setToolTip(QStringLiteral("Shapes with text in the Text panel: a phrase that "
                                               "picks the shape out, or the words written in it."));
    m_vlmScript->setToolTip(QStringLiteral("train_<model>.py, requirements.txt and README.md beside "
                                           "the data: LoRA fine-tuning with Hugging Face TRL on one "
                                           "GPU."));
    m_vlmNote->setWordWrap(true);
    m_vlmNote->setStyleSheet(QStringLiteral("color: #F0B95A;"));

    auto *vlmGrid = new QGridLayout(m_vlmBox);
    vlmGrid->addWidget(m_vlmDetectAll, 0, 0);
    vlmGrid->addWidget(m_vlmCaptions, 0, 1);
    vlmGrid->addWidget(m_vlmDetectClass, 1, 0);
    vlmGrid->addWidget(m_vlmQuestions, 1, 1);
    vlmGrid->addWidget(m_vlmAbsent, 2, 0);
    vlmGrid->addWidget(m_vlmOcr, 2, 1);
    vlmGrid->addWidget(m_vlmSegment, 3, 0);
    vlmGrid->addWidget(m_vlmRegionText, 3, 1);
    vlmGrid->addWidget(m_vlmKeypoints, 4, 0);
    vlmGrid->addWidget(m_vlmScript, 4, 1);
    vlmGrid->addWidget(m_vlmNote, 5, 0, 1, 2);
    connect(m_vlmDetectClass, &QCheckBox::toggled, m_vlmAbsent, &QWidget::setEnabled);
    for (QCheckBox *box : {m_vlmDetectAll, m_vlmDetectClass, m_vlmSegment, m_vlmKeypoints,
                           m_vlmCaptions, m_vlmQuestions, m_vlmOcr, m_vlmRegionText}) {
        connect(box, &QCheckBox::toggled, this, [this] {
            updateVlmNote();
            validate();
        });
    }

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_exportButton = buttons->button(QDialogButtonBox::Ok);
    m_exportButton->setText(QStringLiteral("Export"));

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(m_vlmBox);
    layout->addWidget(m_copyImagesCheck);
    layout->addStretch();
    layout->addWidget(buttons);

    connect(m_formatCombo, &QComboBox::currentIndexChanged, this, &ExportDatasetDialog::onFormatChanged);
    connect(m_browseButton, &QPushButton::clicked, this, &ExportDatasetDialog::onBrowseClicked);
    connect(m_outputEdit, &QLineEdit::textChanged, this, &ExportDatasetDialog::validate);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    // After the Export button exists: ticking the boxes re-validates.
    loadVlmChoices();
    onFormatChanged();
    resize(520, sizeHint().height());
}

const IDatasetFormat *ExportDatasetDialog::selectedFormat() const
{
    return FormatRegistry::formatById(m_formatCombo->currentData().toString());
}

void ExportDatasetDialog::onFormatChanged()
{
    const IDatasetFormat *format = selectedFormat();
    if (!format)
        return;

    m_formatDescription->setText(format->description());

    // PaliGemma / Gemma 4 write every task at once, chosen in their own box;
    // they always use frames marked Done as "nothing here" samples.
    const bool vlm = isVlmFormat();
    m_vlmBox->setVisible(vlm);
    m_taskLabel->setVisible(!vlm);
    m_taskCombo->setVisible(!vlm);
    m_emptyFramesLabel->setVisible(!vlm);
    m_emptyFramesCombo->setVisible(!vlm);
    updateVlmNote();

    // Rebuild the task list from the format's capabilities, keeping the previous
    // choice selected when the new format also supports it.
    const QVariant previous = m_taskCombo->currentData();
    m_taskCombo->clear();
    for (DatasetTask task : allDatasetTasks()) {
        if (format->supportsTask(task))
            m_taskCombo->addItem(datasetTaskDisplayName(task), static_cast<int>(task));
    }
    if (previous.isValid()) {
        const int index = m_taskCombo->findData(previous);
        if (index >= 0)
            m_taskCombo->setCurrentIndex(index);
    }

    // Video frames exist only in memory, so they must be written out.
    if (m_videoSource) {
        m_copyImagesCheck->setChecked(true);
        m_copyImagesCheck->setEnabled(false);
        m_copyImagesCheck->setToolTip(
            QStringLiteral("A video source has no image files to reference, so frames are always written."));
    }

    validate();
}

void ExportDatasetDialog::onBrowseClicked()
{
    const QString start = m_outputEdit->text().isEmpty() ? RecentPaths::dir(RecentPaths::Exports)
                                                         : m_outputEdit->text();
    const QString directory = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Select Export Folder"), start, QFileDialog::ShowDirsOnly);
    if (!directory.isEmpty()) {
        m_outputEdit->setText(directory);
        RecentPaths::remember(RecentPaths::Exports, directory);
    }
}

void ExportDatasetDialog::validate()
{
    if (!m_exportButton)
        return;
    bool anySample = true;
    if (isVlmFormat()) {
        anySample = false;
        for (QCheckBox *box : {m_vlmDetectAll, m_vlmDetectClass, m_vlmSegment, m_vlmKeypoints,
                               m_vlmCaptions, m_vlmQuestions, m_vlmOcr, m_vlmRegionText}) {
            anySample = anySample || box->isChecked();
        }
    }
    m_exportButton->setEnabled(!m_outputEdit->text().trimmed().isEmpty()
                               && m_taskCombo->count() > 0 && anySample);
}

bool ExportDatasetDialog::isVlmFormat() const
{
    return dynamic_cast<const VlmFormat *>(selectedFormat()) != nullptr;
}

void ExportDatasetDialog::setMaskEncoderAvailable(bool available)
{
    m_maskEncoderAvailable = available;
    updateVlmNote();
}

void ExportDatasetDialog::updateVlmNote()
{
    const auto *format = dynamic_cast<const VlmFormat *>(selectedFormat());
    const bool needsEncoder = format && format->model() == VlmFormat::Model::PaliGemma
                              && m_vlmSegment->isChecked() && !m_maskEncoderAvailable;
    m_vlmNote->setText(needsEncoder
                           ? QStringLiteral("PaliGemma's \"segment\" answers need its mask "
                                            "encoder, which is not set up (AI › Model "
                                            "Manager). Segmentation samples will be skipped; "
                                            "everything else is written.")
                           : QString());
    m_vlmNote->setVisible(needsEncoder);
}

void ExportDatasetDialog::loadVlmChoices()
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("export/vlm"));
    const auto load = [&settings](QCheckBox *box, const char *key, bool fallback) {
        box->setChecked(settings.value(QLatin1String(key), fallback).toBool());
    };
    load(m_vlmDetectAll, "detectAll", true);
    load(m_vlmDetectClass, "detectPerClass", true);
    load(m_vlmSegment, "segment", true);
    load(m_vlmKeypoints, "keypoints", true);
    load(m_vlmCaptions, "captions", true);
    load(m_vlmQuestions, "questions", true);
    load(m_vlmOcr, "ocr", true);
    load(m_vlmRegionText, "regionText", true);
    load(m_vlmScript, "script", true);
    m_vlmAbsent->setValue(settings.value(QStringLiteral("absentClasses"), 1).toInt());
    m_vlmAbsent->setEnabled(m_vlmDetectClass->isChecked());
    settings.endGroup();
}

void ExportDatasetDialog::saveVlmChoices() const
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("export/vlm"));
    settings.setValue(QStringLiteral("detectAll"), m_vlmDetectAll->isChecked());
    settings.setValue(QStringLiteral("detectPerClass"), m_vlmDetectClass->isChecked());
    settings.setValue(QStringLiteral("segment"), m_vlmSegment->isChecked());
    settings.setValue(QStringLiteral("keypoints"), m_vlmKeypoints->isChecked());
    settings.setValue(QStringLiteral("captions"), m_vlmCaptions->isChecked());
    settings.setValue(QStringLiteral("questions"), m_vlmQuestions->isChecked());
    settings.setValue(QStringLiteral("ocr"), m_vlmOcr->isChecked());
    settings.setValue(QStringLiteral("regionText"), m_vlmRegionText->isChecked());
    settings.setValue(QStringLiteral("script"), m_vlmScript->isChecked());
    settings.setValue(QStringLiteral("absentClasses"), m_vlmAbsent->value());
    settings.endGroup();
}

void ExportDatasetDialog::accept()
{
    if (isVlmFormat())
        saveVlmChoices();
    QDialog::accept();
}

ExportOptions ExportDatasetDialog::options() const
{
    ExportOptions options;
    options.outputDir = m_outputEdit->text().trimmed();
    options.task = static_cast<DatasetTask>(m_taskCombo->currentData().toInt());
    options.copyImages = m_copyImagesCheck->isChecked();
    options.emptyFrames =
        static_cast<ExportOptions::EmptyFrames>(m_emptyFramesCombo->currentData().toInt());
    options.valSplit = m_valSplitSpin->value();
    options.testSplit = m_testSplitSpin->value();

    options.vlm.records.detectAll = m_vlmDetectAll->isChecked();
    options.vlm.records.detectPerClass = m_vlmDetectClass->isChecked();
    options.vlm.records.absentClassesPerImage = m_vlmAbsent->value();
    options.vlm.records.segment = m_vlmSegment->isChecked();
    options.vlm.records.keypoints = m_vlmKeypoints->isChecked();
    options.vlm.records.captions = m_vlmCaptions->isChecked();
    options.vlm.records.questions = m_vlmQuestions->isChecked();
    options.vlm.records.ocr = m_vlmOcr->isChecked();
    options.vlm.records.regionText = m_vlmRegionText->isChecked();
    options.vlm.writeTrainingScript = m_vlmScript->isChecked();
    return options;
}
