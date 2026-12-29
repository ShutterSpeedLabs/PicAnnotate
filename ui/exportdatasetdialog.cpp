#include "exportdatasetdialog.h"

#include "../core/project.h"
#include "../io/formatregistry.h"
#include "../io/vlmformat.h"
#include "recentpaths.h"
#include "recipedialog.h"
#include "filechooser.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QScreen>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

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
    , m_newSplitCheck(new QCheckBox(this))
    , m_series(new QComboBox(this))
    , m_onlyChecked(new QCheckBox(this))
    , m_leaveOutNeedsFix(new QCheckBox(this))
    , m_changeCheck(new QCheckBox(tr("Change images and classes"), this))
    , m_changeButton(new QPushButton(tr("Choose..."), this))
    , m_changeLabel(new QLabel(this))
    , m_vlmBox(new QGroupBox(QStringLiteral("Samples to write"), this))
    , m_vlmDetectAll(new QCheckBox(QStringLiteral("Detect all classes in one prompt"), this))
    , m_vlmDetectClass(new QCheckBox(QStringLiteral("Detect one class per prompt"), this))
    , m_vlmAbsent(new QSpinBox(this))
    , m_vlmSegment(new QCheckBox(QStringLiteral("Segmentation (polygons)"), this))
    , m_vlmKeypoints(new QCheckBox(QStringLiteral("Keypoints and points"), this))
    , m_vlmCaptions(new QCheckBox(QStringLiteral("Captions"), this))
    , m_vlmQuestions(new QCheckBox(QStringLiteral("Questions and answers"), this))
    , m_vlmOcr(new QCheckBox(QStringLiteral("Text in image (OCR)"), this))
    , m_vlmRegionText(new QCheckBox(QStringLiteral("Find by phrase, read words in shapes"), this))
    , m_vlmRegionCaptions(new QCheckBox(QStringLiteral("Name what is in a box (phrases)"), this))
    , m_boxesBox(new QGroupBox(QStringLiteral("Questions made from your boxes"), this))
    , m_askPresent(new QCheckBox(QStringLiteral("Is it there?"), this))
    , m_askCount(new QCheckBox(QStringLiteral("How many?"), this))
    , m_askList(new QCheckBox(QStringLiteral("What is there?"), this))
    , m_askSide(new QCheckBox(QStringLiteral("Left or right of another"), this))
    , m_askPlace(new QCheckBox(QStringLiteral("Where in the image?"), this))
    , m_askPhrases(new QCheckBox(QStringLiteral("Find \"the car on the left\""), this))
    , m_askPerImage(new QSpinBox(this))
    , m_askEnglish(new QCheckBox(QStringLiteral("English"), this))
    , m_askHindi(new QCheckBox(QStringLiteral("Hindi"), this))
    , m_wordsButton(new QPushButton(QStringLiteral("Names and Wordings..."), this))
    , m_checkButton(new QPushButton(QStringLiteral("Check First..."), this))
    , m_vlmUnreviewed(new QCheckBox(this))
    , m_vlmScript(new QCheckBox(QStringLiteral("Write a starter training script"), this))
    , m_vlmOthers(new QCheckBox(QStringLiteral("Files for LLaMA-Factory and ms-swift"), this))
    , m_vlmChats(new QCheckBox(QStringLiteral("Chats about images and clips"), this))
    , m_vlmEvents(new QCheckBox(QStringLiteral("Questions about events"), this))
    , m_clipRate(new QDoubleSpinBox(this))
    , m_clipFrames(new QSpinBox(this))
    , m_everyNth(new QSpinBox(this))
    , m_imageSize(new QComboBox(this))
    , m_parts(new QComboBox(this))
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
    m_emptyFramesCombo->addItem(QStringLiteral("Include frames marked complete"),
                                static_cast<int>(ExportOptions::EmptyFrames::ReviewedOnly));
    m_emptyFramesCombo->addItem(QStringLiteral("Include every frame"),
                                static_cast<int>(ExportOptions::EmptyFrames::All));
    m_emptyFramesCombo->setToolTip(
        QStringLiteral("Frames with no shapes become background samples (an image with no "
                       "objects). Only frames marked complete (Annotate > Boxes Complete, or "
                       "Mark Frame Done) are known to be empty; \"every frame\" also includes "
                       "frames nobody has annotated yet."));

    const QString splitTip = QStringLiteral(
        "Fraction of the exported frames held out. The project keeps its split, so an image "
        "never moves from validation into training when you export again. Frames of one video "
        "stay together when there are enough videos; otherwise a video is shared in long runs of "
        "neighbouring frames.");
    for (QDoubleSpinBox *spin : {m_valSplitSpin, m_testSplitSpin}) {
        spin->setRange(0.0, 0.5);
        spin->setSingleStep(0.05);
        spin->setDecimals(2);
        spin->setValue(0.0);
        spin->setToolTip(splitTip);
        connect(spin, &QDoubleSpinBox::valueChanged, this, [this] { m_splitChosen = true; });
    }
    m_newSplitCheck->setText(QStringLiteral("Divide the images afresh"));
    m_newSplitCheck->setToolTip(QStringLiteral("Forget which images earlier exports held out. "
                                               "Scores from before can then not be compared with "
                                               "new ones."));
    m_newSplitCheck->hide();

    auto *outputRow = new QHBoxLayout;
    outputRow->addWidget(m_outputEdit);
    m_outputEdit->setPlaceholderText(QStringLiteral("Choose a folder to write into"));
    m_outputEdit->setAccessibleName(QStringLiteral("Output folder"));
    outputRow->addWidget(m_browseButton);

    auto *form = new QFormLayout;
    form->addRow(QStringLiteral("Format:"), m_formatCombo);
    form->addRow(QString(), m_formatDescription);
    m_taskLabel = new QLabel(QStringLiteral("Task:"), this);
    form->addRow(m_taskLabel, m_taskCombo);
    form->addRow(QStringLiteral("Output folder:"), outputRow);
    auto *splitRow = new QHBoxLayout;
    splitRow->addWidget(m_valSplitSpin, 1);
    splitRow->addSpacing(8);
    splitRow->addWidget(new QLabel(QStringLiteral("Test split:"), this));
    splitRow->addWidget(m_testSplitSpin, 1);
    form->addRow(QStringLiteral("Validation split:"), splitRow);
    form->addRow(QString(), m_newSplitCheck);
    m_series->setObjectName(QStringLiteral("keepTogether"));
    m_series->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_series->setMinimumContentsLength(10);
    m_series->setToolTip(tr("Images of one recording are nearly the same. They go into one part together, or a model is examined on what it has learnt by heart."));
    // In the row of the split: the window has no room for another one on a small screen.
    auto *together = new QLabel(tr("Together:"), this);
    together->setObjectName(QStringLiteral("keepTogetherLabel"));
    together->setToolTip(m_series->toolTip());
    splitRow->addSpacing(8);
    splitRow->addWidget(together);
    splitRow->addWidget(m_series, 2);
    // Only where images are divided now: a split that is kept stays as it is.
    const auto showSeries = [this] {
        const bool divides = m_valSplitSpin->value() + m_testSplitSpin->value() > 0.0 && (m_newSplitCheck->isHidden() || m_newSplitCheck->isChecked());
        m_series->setEnabled(divides);
    };
    connect(m_valSplitSpin, &QDoubleSpinBox::valueChanged, this, showSeries);
    connect(m_testSplitSpin, &QDoubleSpinBox::valueChanged, this, showSeries);
    connect(m_newSplitCheck, &QCheckBox::toggled, this, showSeries);
    showSeries();
    m_everyNth->setRange(1, 1000);
    m_everyNth->setSpecialValueText(QStringLiteral("All of them"));
    m_everyNth->setPrefix(QStringLiteral("One in "));
    m_everyNth->setToolTip(QStringLiteral("Neighbouring frames of a video are nearly the same. One in 10 teaches about as "
                                          "much and trains ten times faster."));
    form->addRow(QStringLiteral("Frames to use:"), m_everyNth);
    // What the model sees: which objects are too small, and what to do about it.
    m_imageSize->setToolTip(QStringLiteral("The size you are going to train with. Images are not changed; this says which "
                                           "objects are too small for the model to see."));
    m_parts->addItem(QStringLiteral("Whole images only"), 0);
    m_parts->addItem(QStringLiteral("Also parts, up to 2 × 2"), 2);
    m_parts->addItem(QStringLiteral("Also parts, up to 3 × 3"), 3);
    m_parts->addItem(QStringLiteral("Also parts, up to 4 × 4"), 4);
    m_parts->setToolTip(QStringLiteral("Where objects are too small to see in the whole image, cuts out parts of it as "
                                       "further training images. Only images whose boxes are complete, and only parts that "
                                       "hold such an object. Cut images in the same way when you use the model."));
    m_seesRow = new QWidget(this);
    auto *sees = new QHBoxLayout(m_seesRow);
    sees->setContentsMargins(0, 0, 0, 0);
    sees->addWidget(m_imageSize, 1);
    sees->addSpacing(8);
    sees->addWidget(new QLabel(QStringLiteral("Small objects:"), m_seesRow));
    sees->addWidget(m_parts, 1);
    m_seesLabel = new QLabel(QStringLiteral("Model sees:"), this);
    form->addRow(m_seesLabel, m_seesRow);
    m_emptyFramesLabel = new QLabel(QStringLiteral("Frames with no shapes:"), this);
    form->addRow(m_emptyFramesLabel, m_emptyFramesCombo);
    m_leaveOutNeedsFix->setObjectName(QStringLiteral("leaveOutNeedsFix"));
    m_onlyChecked->setObjectName(QStringLiteral("onlyChecked"));
    m_leaveOutNeedsFix->setChecked(true);
    form->addRow(QString(), m_leaveOutNeedsFix);
    form->addRow(QString(), m_onlyChecked);
    m_leaveOutNeedsFix->hide();
    m_onlyChecked->hide();
    m_changeCheck->setObjectName(QStringLiteral("exportChange"));
    m_changeButton->setObjectName(QStringLiteral("exportChangeChoose"));
    m_changeCheck->setToolTip(tr("Another size, parts of the images, joined classes, and further training images that are turned, mirrored or darkened. "
                                 "Your project and images stay as they are."));
    m_changeLabel->setWordWrap(true);
    m_changeLabel->setStyleSheet(QStringLiteral("color: gray;"));
    m_recipe = DatasetRecipe::fromJson(QJsonDocument::fromJson(QSettings().value(QStringLiteral("export/recipe")).toByteArray()).object());
    auto *changeRow = new QHBoxLayout;
    changeRow->addWidget(m_changeCheck);
    changeRow->addWidget(m_changeButton);
    changeRow->addStretch();
    form->addRow(QString(), changeRow);
    form->addRow(QString(), m_changeLabel);
    m_changeLabel->hide();
    m_changeButton->setEnabled(false);
    const auto showChange = [this] {
        m_changeButton->setEnabled(m_changeCheck->isChecked() && m_project);
        m_changeLabel->setVisible(m_changeCheck->isChecked());
        m_changeLabel->setText(m_recipe.summary());
        if (m_changeCheck->isChecked())
            m_copyImagesCheck->setChecked(true);
        m_copyImagesCheck->setEnabled(!m_changeCheck->isChecked() && !m_videoSource);
        fitHeight();
    };
    const auto choose = [this, showChange] {
        if (!m_project)
            return;
        RecipeDialog dialog(*m_project, m_recipe, this);
        if (dialog.exec() == QDialog::Accepted) {
            m_recipe = dialog.recipe();
            QSettings().setValue(QStringLiteral("export/recipe"), QJsonDocument(m_recipe.toJson()).toJson(QJsonDocument::Compact));
        }
        showChange();
    };
    connect(m_changeButton, &QPushButton::clicked, this, choose);
    connect(m_changeCheck, &QCheckBox::toggled, this, [this, showChange, choose](bool on) {
        showChange();
        if (on && m_recipe.isEmpty())
            choose();
        if (on && m_recipe.isEmpty())
            m_changeCheck->setChecked(false);   // nothing was chosen
    });

    // ---- sample choices for vision-language models -------------------------------
    m_vlmAbsent->setRange(0, 5);
    m_vlmAbsent->setPrefix(QStringLiteral("+ "));
    m_vlmAbsent->setSuffix(QStringLiteral(" absent class(es) per image"));
    m_vlmAbsent->setToolTip(QStringLiteral("Also ask, on each image, for classes that are not on "
                                           "it, answered with nothing, so the model learns to "
                                           "say \"none\"."));
    m_vlmDetectAll->setToolTip(QStringLiteral("\"detect car ; bus ; person\" on every image whose "
                                              "boxes are complete. Those with nothing on them "
                                              "become \"nothing here\" samples."));
    m_vlmUnreviewed->setText(QStringLiteral("Include text nobody has reviewed"));
    m_vlmUnreviewed->setToolTip(QStringLiteral("Text a model wrote, which you have not accepted or "
                                               "edited in the Text panel. Its mistakes would be "
                                               "learnt too."));
    m_vlmUnreviewed->hide();
    m_vlmRegionText->setToolTip(QStringLiteral("Shapes with text in the Text panel: a phrase that "
                                               "picks the shape out, or the words written in it."));
    m_vlmScript->setToolTip(QStringLiteral("train_<model>.py, requirements.txt and README.md beside "
                                           "the data: fine-tuning with Hugging Face Transformers on one "
                                           "GPU."));
    m_vlmOthers->setToolTip(QStringLiteral("The same samples once more, as these two training programs read them: "
                                           "messages_train.jsonl, messages_val.jsonl and dataset_info.json."));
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
    vlmGrid->addWidget(m_vlmRegionCaptions, 4, 1);
    vlmGrid->addWidget(m_vlmUnreviewed, 5, 1);
    m_vlmChats->setToolTip(QStringLiteral("What you wrote in the Clips panel: questions about a stretch of video, about "
                                          "several images, or several in a row."));
    m_vlmEvents->setToolTip(QStringLiteral("When does it happen, and what happens then: made from the events in the Clips "
                                           "panel."));
    m_clipRate->setRange(0.1, 30.0);
    m_clipRate->setDecimals(1);
    m_clipRate->setValue(2.0);
    m_clipRate->setSuffix(QStringLiteral(" frames a second"));
    m_clipRate->setToolTip(QStringLiteral("How many frames of a clip the model gets. More shows quick movements, and takes "
                                          "more memory and time."));
    m_clipFrames->setRange(2, 256);
    m_clipFrames->setValue(32);
    m_clipFrames->setPrefix(QStringLiteral("at most "));
    m_clipFrames->setToolTip(QStringLiteral("Longer clips get fewer frames a second instead of more frames."));
    m_clipRow = new QWidget(m_vlmBox);
    auto *clips = new QHBoxLayout(m_clipRow);
    clips->setContentsMargins(0, 0, 0, 0);
    clips->addWidget(new QLabel(QStringLiteral("Clips:"), m_clipRow));
    clips->addWidget(m_clipRate);
    clips->addWidget(m_clipFrames);
    clips->addStretch();
    vlmGrid->addWidget(m_vlmChats, 6, 0);
    vlmGrid->addWidget(m_vlmEvents, 6, 1);
    vlmGrid->addWidget(m_clipRow, 7, 0, 1, 2);
    vlmGrid->setRowStretch(8, 1);

    // ---- questions made from the boxes ---------------------------------------------
    m_boxesBox->setToolTip(QStringLiteral("Worked out from the boxes of the images marked complete, and chosen so that "
                                          "every answer comes up about equally often: as many \"no\" as \"yes\", all "
                                          "numbers, left as often as right. Without that a model learns to guess."));
    m_askPhrases->setToolTip(QStringLiteral("Asks for the outermost object of a class by its place. In English only."));
    m_askPerImage->setRange(1, 20);
    m_askPerImage->setPrefix(QStringLiteral("up to "));
    m_askPerImage->setSuffix(QStringLiteral(" questions per image"));
    m_wordsButton->setToolTip(QStringLiteral("What the dataset calls your classes, and how the questions are worded."));
    m_checkButton->setToolTip(QStringLiteral("See the samples these choices give, and what to put right before training."));
    m_vlmRegionCaptions->setToolTip(QStringLiteral("Gives the box and asks for the phrase you wrote for it: the other way "
                                                   "round from finding an object by its phrase."));
    auto *boxesGrid = new QGridLayout(m_boxesBox);
    boxesGrid->addWidget(m_askPresent, 0, 0);
    boxesGrid->addWidget(m_askSide, 0, 1);
    boxesGrid->addWidget(m_askCount, 1, 0);
    boxesGrid->addWidget(m_askPlace, 1, 1);
    boxesGrid->addWidget(m_askList, 2, 0);
    boxesGrid->addWidget(m_askPhrases, 2, 1);
    boxesGrid->addWidget(m_askPerImage, 3, 0, 1, 2);
    auto *languages = new QHBoxLayout;
    languages->addWidget(m_askEnglish);
    languages->addWidget(m_askHindi);
    languages->addStretch();
    languages->addWidget(m_wordsButton);
    boxesGrid->addLayout(languages, 4, 0, 1, 2);
    boxesGrid->setRowStretch(5, 1);
    connect(m_wordsButton, &QPushButton::clicked, this, &ExportDatasetDialog::trainingWordsRequested);
    connect(m_checkButton, &QPushButton::clicked, this, &ExportDatasetDialog::checkRequested);
    // A question needs a language.
    for (const auto &[box, other] : {std::pair{m_askEnglish, m_askHindi}, std::pair{m_askHindi, m_askEnglish}}) {
        connect(box, &QCheckBox::toggled, this, [other](bool on) {
            if (!on && !other->isChecked())
                other->setChecked(true);
        });
    }
    connect(m_vlmDetectClass, &QCheckBox::toggled, m_vlmAbsent, &QWidget::setEnabled);
    for (const auto &entry : sampleChecks()) {
        connect(entry.first, &QCheckBox::toggled, this, [this] {
            updateVlmNote();
            validate();
        });
    }

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_exportButton = buttons->button(QDialogButtonBox::Ok);
    m_exportButton->setText(QStringLiteral("Export"));
    buttons->addButton(m_checkButton, QDialogButtonBox::ActionRole);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    // Side by side: one above the other they are too high for a small screen.
    auto *samplesRow = new QHBoxLayout;
    samplesRow->addWidget(m_vlmBox, 5);
    samplesRow->addWidget(m_boxesBox, 4);
    layout->addLayout(samplesRow);
    layout->addWidget(m_vlmNote);
    auto *filesRow = new QHBoxLayout;
    filesRow->addWidget(m_copyImagesCheck);
    filesRow->addWidget(m_vlmScript);
    filesRow->addWidget(m_vlmOthers);
    filesRow->addStretch();
    layout->addLayout(filesRow);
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

DatasetRecipe ExportDatasetDialog::recipe() const
{
    return m_changeCheck->isChecked() ? m_recipe : DatasetRecipe();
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

    // Vision-language formats write every task at once, chosen in their own box;
    // they always use complete frames without shapes as "nothing here" samples.
    const bool vlm = isVlmFormat();
    const bool wholeImages = format->supportedTasks() == QSet<DatasetTask>{DatasetTask::Classification};
    const bool hasTasks = !format->writesEveryTask() && format->supportedTasks().size() > 1;
    m_vlmBox->setVisible(vlm);
    m_boxesBox->setVisible(vlm);
    m_checkButton->setVisible(vlm);
    m_vlmScript->setVisible(vlm);
    m_seesLabel->setVisible(vlm);
    m_seesRow->setVisible(vlm);
    updateModelChoices();
    m_taskLabel->setVisible(hasTasks);
    m_taskCombo->setVisible(hasTasks);
    m_emptyFramesLabel->setVisible(!vlm && !wholeImages);
    m_emptyFramesCombo->setVisible(!vlm && !wholeImages);
    updateVlmNote();
    suggestSplit();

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
    const QString directory = FileChooser::getExistingDirectory(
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
        for (const auto &entry : sampleChecks())
            anySample = anySample || (entry.first->isChecked() && entry.first->isEnabled()
                                      && (m_hasMedia || (entry.first != m_vlmChats && entry.first != m_vlmEvents)));
    }
    m_checkButton->setEnabled(anySample);
    const bool folder = !m_outputEdit->text().trimmed().isEmpty();
    m_exportButton->setEnabled(folder && m_taskCombo->count() > 0 && anySample);
    m_exportButton->setToolTip(!folder ? QStringLiteral("Choose an output folder first.")
                               : !anySample ? QStringLiteral("Choose at least one kind of sample.") : QString());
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

void ExportDatasetDialog::setProject(const Project &project)
{
    m_project = &project;
    m_framesWithShapes = m_framesComplete = m_draftTexts = 0;
    const int needsFix = int(project.framesWithStatus(ReviewStatus::NeedsFix).size());
    const int checked = int(project.framesWithStatus(ReviewStatus::Checked).size());
    m_leaveOutNeedsFix->setText(QStringLiteral("Leave out %1 image(s) that need fixing").arg(needsFix));
    m_leaveOutNeedsFix->setVisible(needsFix > 0);
    m_onlyChecked->setText(QStringLiteral("Only the %1 image(s) that were checked in a review").arg(checked));
    m_onlyChecked->setVisible(checked > 0);
    for (int frame : project.annotatedFrameIndices()) {
        const FrameAnnotations &stored = project.annotationsAt(frame);
        const QVector<AnnoShape> shapes = project.resolvedShapes(frame);
        if (!shapes.isEmpty()) {
            ++m_framesWithShapes;
            m_framesComplete += stored.boxesComplete() ? 1 : 0;
        }
        for (const ImageText &text : stored.texts())
            m_draftTexts += !text.isEmpty() && text.origin.isDraft() ? 1 : 0;
        for (const AnnoShape &shape : shapes)
            m_draftTexts += !shape.text().isEmpty() && shape.text().origin.isDraft() ? 1 : 0;
    }
    m_vlmUnreviewed->setText(QStringLiteral("Include %1 text(s) nobody has reviewed").arg(m_draftTexts));
    m_vlmUnreviewed->setVisible(m_draftTexts > 0);

    m_series->clear();
    m_seriesChoices.clear();
    if (!project.isVideoSource()) {
        ImportedDataset names;
        for (int i = 0; i < project.frameCount(); ++i)
            names.imageFileNames.append(project.frameLabel(i));
        m_seriesChoices = LayoutAdvice::recordingChoices(names);
    }
    if (std::none_of(m_seriesChoices.cbegin(), m_seriesChoices.cend(), [&project](const auto &one) { return one.rule == project.seriesRule(); }))
        m_seriesChoices.prepend({project.seriesRule(), 0, QString()});
    for (const LayoutAdvice::SeriesChoice &one : std::as_const(m_seriesChoices)) {
        const QString many = one.recordings > 0 ? tr(": %n group(s)", nullptr, one.recordings) : QString();
        const QString text = one.rule.kind == SeriesRule::Kind::Folder ? tr("Each folder like \"%1\"").arg(one.example)
                             : one.rule.kind == SeriesRule::Kind::Name ? tr("Names like \"%1\", # counts").arg(one.example)
                             : one.rule.kind == SeriesRule::Kind::Alone ? tr("Nothing: every image for itself") : tr("What the names say");
        m_series->addItem(one.rule.kind == SeriesRule::Kind::Alone ? text : text + many);
        if (one.rule == project.seriesRule())
            m_series->setCurrentIndex(m_series->count() - 1);
    }
    m_series->setVisible(m_seriesChoices.size() > 1);
    if (auto *label = findChild<QLabel *>(QStringLiteral("keepTogetherLabel")))
        label->setVisible(m_seriesChoices.size() > 1);
    m_series->view()->setMinimumWidth(m_series->view()->sizeHintForColumn(0) + 24);

    m_hasMedia = !project.mediaTexts().conversations.isEmpty() || !project.mediaTexts().events.isEmpty();
    updateModelChoices();
    const DatasetSplit &split = project.datasetSplit();
    if (!split.isEmpty()) {
        m_valSplitSpin->setValue(split.val);
        m_testSplitSpin->setValue(split.test);
        m_splitChosen = true;
        m_splitSeed = split.seed + 1;
        m_newSplitCheck->setText(QStringLiteral("Divide the images afresh (now %1 train, %2 val, %3 test)")
                                     .arg(split.count(DatasetPart::Train))
                                     .arg(split.count(DatasetPart::Val))
                                     .arg(split.count(DatasetPart::Test)));
        m_newSplitCheck->show();
    }
    updateVlmNote();   // also makes room for what has just been shown
}

// The training scripts written with a vision-language export score the
// validation part, so there it is on unless the user decides otherwise.
void ExportDatasetDialog::suggestSplit()
{
    if (m_splitChosen)
        return;
    m_valSplitSpin->setValue(isVlmFormat() ? 0.1 : 0.0);
    m_splitChosen = false;   // setValue() counts as a choice
}

void ExportDatasetDialog::updateModelChoices()
{
    const auto *format = dynamic_cast<const VlmFormat *>(selectedFormat());
    m_vlmOthers->setVisible(format && VlmFormat::hasOtherTrainers(format->model()));
    if (!format)
        return;
    const VlmModel model = format->model();
    const QString name = VlmModels::name(model);
    QSettings settings;
    const int size = settings.value(QStringLiteral("export/vlm/imageSize_") + VlmModels::id(model),
                                    VlmModels::defaultImageSize(model)).toInt();
    m_imageSize->clear();
    for (int one : VlmModels::imageSizes(model))
        m_imageSize->addItem(VlmModels::imageSizeText(model, one), one);
    m_imageSize->setCurrentIndex(std::max(0, m_imageSize->findData(size)));
    const auto allow = [](QCheckBox *box, bool can, const QString &why) {
        box->setEnabled(can);
        box->setToolTip(can ? QString() : why);
    };
    allow(m_vlmSegment, VlmModels::canDo(model, Vlm::Task::Segment),
          QStringLiteral("%1 has no way of its own to write an outline. Polygons are still used as boxes.").arg(name));
    allow(m_vlmKeypoints, VlmModels::canDo(model, Vlm::Task::Keypoints),
          QStringLiteral("%1 has no way of its own to write keypoints.").arg(name));
    // Shown where the project has something for them.
    const QString oneImage = QStringLiteral("%1 takes one image and one question at a time.").arg(name);
    for (QCheckBox *box : {m_vlmChats, m_vlmEvents}) {
        box->setVisible(m_hasMedia);
        box->setEnabled(VlmModels::isChat(model));
        if (!VlmModels::isChat(model))
            box->setToolTip(oneImage);
    }
    m_clipRow->setVisible(m_hasMedia && VlmModels::isChat(model));
    const bool hindi = VlmModels::knows(model, QStringLiteral("hi"));
    m_askHindi->setEnabled(hindi);
    m_askHindi->setToolTip(hindi ? QStringLiteral("For classes that have a Hindi name; type them under \"Names and "
                                                  "Wordings\".")
                                 : QStringLiteral("%1 knows only English.").arg(name));
}

void ExportDatasetDialog::updateVlmNote()
{
    const auto *format = dynamic_cast<const VlmFormat *>(selectedFormat());
    const bool needsEncoder = format && format->model() == VlmFormat::Model::PaliGemma
                              && m_vlmSegment->isChecked() && !m_maskEncoderAvailable;
    QStringList notes;
    bool listsObjects = m_vlmDetectAll->isChecked() || m_vlmDetectClass->isChecked()
                        || m_vlmSegment->isChecked() || m_vlmKeypoints->isChecked();
    for (QCheckBox *box : {m_askPresent, m_askCount, m_askList, m_askSide, m_askPlace, m_askPhrases})
        listsObjects = listsObjects || box->isChecked();
    if (format && listsObjects && m_framesComplete < m_framesWithShapes) {
        notes << QStringLiteral("Boxes are marked complete on %1 of the %2 images with shapes. "
                                "Samples that need every object come only from those (Annotate › Boxes "
                                "Complete).")
                     .arg(m_framesComplete)
                     .arg(m_framesWithShapes);
    }
    if (needsEncoder) {
        notes << QStringLiteral("PaliGemma's \"segment\" answers need its mask encoder, which is "
                                "not set up (AI › Model Manager). Segmentation samples will be "
                                "skipped; everything else is written.");
    }
    m_vlmNote->setText(notes.join(QStringLiteral("\n\n")));
    m_vlmNote->setVisible(!notes.isEmpty());
    fitHeight();
}

// Rows come and go with the format and the project. The window grows with them,
// as a layout given too little room squeezes its fields until they cannot be
// read.
void ExportDatasetDialog::fitHeight()
{
    if (!layout())
        return;
    layout()->activate();
    const int wide = std::max(width(), layout()->totalMinimumSize().width());
    const int needed = layout()->hasHeightForWidth() ? layout()->totalHeightForWidth(wide)
                                                     : sizeHint().height();
    resize(wide, std::max(height(), needed));
    if (!isVisible())
        return;
    // Growing downwards must not take the buttons off the screen.
    const QRect room = screen()->availableGeometry();
    QRect frame = frameGeometry();
    frame.moveRight(std::min(frame.right(), room.right()));
    frame.moveBottom(std::min(frame.bottom(), room.bottom()));
    move(std::max(frame.left(), room.left()), std::max(frame.top(), room.top()));
}

QVector<QPair<QCheckBox *, const char *>> ExportDatasetDialog::sampleChecks() const
{
    return {{m_vlmDetectAll, "detectAll"}, {m_vlmDetectClass, "detectPerClass"}, {m_vlmSegment, "segment"},
            {m_vlmKeypoints, "keypoints"}, {m_vlmCaptions, "captions"}, {m_vlmQuestions, "questions"},
            {m_vlmOcr, "ocr"}, {m_vlmRegionText, "regionText"}, {m_vlmRegionCaptions, "regionCaptions"},
            {m_askPresent, "askPresent"}, {m_askCount, "askCount"}, {m_askList, "askList"},
            {m_askSide, "askSide"}, {m_askPlace, "askPlace"}, {m_askPhrases, "askPhrases"},
            {m_vlmChats, "chats"}, {m_vlmEvents, "events"}};
}

int ExportDatasetDialog::savedParts()
{
    return QSettings().value(QStringLiteral("export/vlm/parts"), 0).toInt();
}

Vlm::Options ExportDatasetDialog::savedSamples()
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("export/vlm"));
    const auto on = [&settings](const char *key) { return settings.value(QLatin1String(key), true).toBool(); };
    Vlm::Options options;
    options.detectAll = on("detectAll");
    options.detectPerClass = on("detectPerClass");
    options.absentClassesPerImage = settings.value(QStringLiteral("absentClasses"), 1).toInt();
    options.segment = on("segment");
    options.keypoints = on("keypoints");
    options.captions = on("captions");
    options.questions = on("questions");
    options.ocr = on("ocr");
    options.regionText = on("regionText");
    options.regionCaptions = on("regionCaptions");
    options.fromBoxes.present = on("askPresent");
    options.fromBoxes.count = on("askCount");
    options.fromBoxes.list = on("askList");
    options.fromBoxes.side = on("askSide");
    options.fromBoxes.place = on("askPlace");
    options.fromBoxes.refer = on("askPhrases");
    options.fromBoxes.perImage = settings.value(QStringLiteral("askPerImage"), 5).toInt();
    options.fromBoxes.languages =
        settings.value(QStringLiteral("askLanguages"), QStringList{QStringLiteral("en")}).toStringList();
    return options;
}

void ExportDatasetDialog::loadVlmChoices()
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("export/vlm"));
    for (const auto &[box, key] : sampleChecks())
        box->setChecked(settings.value(QLatin1String(key), true).toBool());
    m_vlmScript->setChecked(settings.value(QStringLiteral("script"), true).toBool());
    m_vlmOthers->setChecked(settings.value(QStringLiteral("otherTrainers"), true).toBool());
    m_vlmAbsent->setValue(settings.value(QStringLiteral("absentClasses"), 1).toInt());
    m_vlmAbsent->setEnabled(m_vlmDetectClass->isChecked());
    const Vlm::Options saved = savedSamples();
    m_askPerImage->setValue(saved.fromBoxes.perImage);
    m_askHindi->setChecked(saved.fromBoxes.languages.contains(QLatin1String("hi")));
    m_askEnglish->setChecked(saved.fromBoxes.languages.contains(QLatin1String("en")) || !m_askHindi->isChecked());
    m_parts->setCurrentIndex(std::max(0, m_parts->findData(settings.value(QStringLiteral("parts"), 0).toInt())));
    m_clipRate->setValue(settings.value(QStringLiteral("clipRate"), 2.0).toDouble());
    m_clipFrames->setValue(settings.value(QStringLiteral("clipFrames"), 32).toInt());
}

void ExportDatasetDialog::saveVlmChoices() const
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("export/vlm"));
    for (const auto &[box, key] : sampleChecks())
        settings.setValue(QLatin1String(key), box->isChecked());
    settings.setValue(QStringLiteral("askPerImage"), m_askPerImage->value());
    settings.setValue(QStringLiteral("askLanguages"), options().vlm.records.fromBoxes.languages);
    settings.setValue(QStringLiteral("script"), m_vlmScript->isChecked());
    settings.setValue(QStringLiteral("otherTrainers"), m_vlmOthers->isChecked());
    settings.setValue(QStringLiteral("absentClasses"), m_vlmAbsent->value());
    settings.setValue(QStringLiteral("parts"), m_parts->currentData());
    settings.setValue(QStringLiteral("clipRate"), m_clipRate->value());
    settings.setValue(QStringLiteral("clipFrames"), m_clipFrames->value());
    if (const auto *format = dynamic_cast<const VlmFormat *>(selectedFormat()))
        settings.setValue(QStringLiteral("imageSize_") + VlmModels::id(format->model()), m_imageSize->currentData());
    settings.endGroup();
}

void ExportDatasetDialog::accept()
{
    if (isVlmFormat())
        saveVlmChoices();
    QDialog::accept();
}

SeriesRule ExportDatasetDialog::seriesRule() const
{
    return m_seriesChoices.value(m_series->currentIndex()).rule;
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
    options.newSplit = m_newSplitCheck->isChecked();
    options.splitSeed = m_splitSeed;
    options.leaveOutNeedsFix = m_leaveOutNeedsFix->isChecked();
    options.onlyChecked = m_onlyChecked->isChecked();

    options.vlm.records.detectAll = m_vlmDetectAll->isChecked();
    options.vlm.records.detectPerClass = m_vlmDetectClass->isChecked();
    options.vlm.records.absentClassesPerImage = m_vlmAbsent->value();
    options.vlm.records.segment = m_vlmSegment->isChecked();
    options.vlm.records.keypoints = m_vlmKeypoints->isChecked();
    options.vlm.records.captions = m_vlmCaptions->isChecked();
    options.vlm.records.questions = m_vlmQuestions->isChecked();
    options.vlm.records.ocr = m_vlmOcr->isChecked();
    options.vlm.records.regionText = m_vlmRegionText->isChecked();
    options.vlm.records.regionCaptions = m_vlmRegionCaptions->isChecked();
    options.vlm.records.unreviewedText = m_vlmUnreviewed->isChecked();
    Vlm::Options::FromBoxes &ask = options.vlm.records.fromBoxes;
    ask.present = m_askPresent->isChecked();
    ask.count = m_askCount->isChecked();
    ask.list = m_askList->isChecked();
    ask.side = m_askSide->isChecked();
    ask.place = m_askPlace->isChecked();
    ask.refer = m_askPhrases->isChecked();
    ask.perImage = m_askPerImage->value();
    ask.languages.clear();
    if (m_askEnglish->isChecked())
        ask.languages << QStringLiteral("en");
    if (m_askHindi->isChecked())
        ask.languages << QStringLiteral("hi");
    options.vlm.writeTrainingScript = m_vlmScript->isChecked();
    options.vlm.otherTrainers = m_vlmOthers->isChecked();
    options.vlm.imageSize = m_imageSize->currentData().toInt();
    options.vlm.parts = isVlmFormat() ? m_parts->currentData().toInt() : 0;
    options.everyNth = m_everyNth->value();
    options.vlm.talks.chats = m_vlmChats->isChecked();
    options.vlm.talks.events = m_vlmEvents->isChecked();
    options.vlm.talks.perSecond = m_clipRate->value();
    options.vlm.talks.mostFrames = m_clipFrames->value();
    return options;
}
