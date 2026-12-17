#include "exportdatasetdialog.h"

#include "../io/formatregistry.h"
#include "recentpaths.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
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
    form->addRow(QStringLiteral("Task:"), m_taskCombo);
    form->addRow(QStringLiteral("Output folder:"), outputRow);
    form->addRow(QStringLiteral("Validation split:"), m_valSplitSpin);
    form->addRow(QStringLiteral("Test split:"), m_testSplitSpin);
    form->addRow(QStringLiteral("Frames with no shapes:"), m_emptyFramesCombo);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_exportButton = buttons->button(QDialogButtonBox::Ok);
    m_exportButton->setText(QStringLiteral("Export"));

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(m_copyImagesCheck);
    layout->addStretch();
    layout->addWidget(buttons);

    connect(m_formatCombo, &QComboBox::currentIndexChanged, this, &ExportDatasetDialog::onFormatChanged);
    connect(m_browseButton, &QPushButton::clicked, this, &ExportDatasetDialog::onBrowseClicked);
    connect(m_outputEdit, &QLineEdit::textChanged, this, &ExportDatasetDialog::validate);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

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
    m_exportButton->setEnabled(!m_outputEdit->text().trimmed().isEmpty()
                               && m_taskCombo->count() > 0);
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
    return options;
}
