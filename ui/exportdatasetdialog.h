#ifndef EXPORTDATASETDIALOG_H
#define EXPORTDATASETDIALOG_H

#include <QDialog>

#include "../io/layoutadvice.h"
#include "../io/datasetformat.h"
#include "../io/datasetrecipe.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;

// Format-driven export dialog: the task list, and whether "copy images" can be
// turned off, follow whatever the selected format and source actually support.
class ExportDatasetDialog : public QDialog
{
    Q_OBJECT
public:
    explicit ExportDatasetDialog(bool videoSource, QWidget *parent = nullptr);

    const IDatasetFormat *selectedFormat() const;
    ExportOptions options() const;
    // What stays together when the images are divided; the project keeps it.
    SeriesRule seriesRule() const;

    // What is changed on the way out, see DatasetRecipe.
    DatasetRecipe recipe() const;

    // Whether PaliGemma's mask encoder is set up; without it the dialog says
    // that segmentation samples will be skipped.
    void setMaskEncoderAvailable(bool available);

    // What the project has to offer, so the dialog can say beforehand what an
    // export would leave out, and offers the split earlier exports used.
    void setProject(const Project &project);

    // The samples chosen the last time, for a check without this window.
    static Vlm::Options savedSamples();
    static int savedParts();

    void accept() override;

signals:
    // PaliGemma / Gemma 4: look at what the present choices would write.
    void checkRequested();
    void trainingWordsRequested();

private slots:
    void onFormatChanged();
    void onBrowseClicked();
    void validate();

private:
    bool m_videoSource;

    QComboBox *m_formatCombo;
    QLabel *m_formatDescription;
    QComboBox *m_taskCombo;
    QLineEdit *m_outputEdit;
    QPushButton *m_browseButton;
    QCheckBox *m_copyImagesCheck;
    QComboBox *m_emptyFramesCombo;
    QDoubleSpinBox *m_valSplitSpin;
    QDoubleSpinBox *m_testSplitSpin;
    QCheckBox *m_newSplitCheck;
    QComboBox *m_series;
    QVector<LayoutAdvice::SeriesChoice> m_seriesChoices;
    QCheckBox *m_onlyChecked;    // both only where images were reviewed
    QCheckBox *m_leaveOutNeedsFix;
    bool m_splitChosen = false;   // by the user, or by an earlier export
    quint32 m_splitSeed = 0;      // for a new split: one not used before
    QPushButton *m_exportButton = nullptr;
    const Project *m_project = nullptr;
    DatasetRecipe m_recipe;
    QCheckBox *m_changeCheck;
    QPushButton *m_changeButton;
    QLabel *m_changeLabel;

    // ---- PaliGemma / Gemma 4 ----------------------------------------------------
    bool isVlmFormat() const;
    // Every check box that adds a kind of sample, with its key in the settings.
    QVector<QPair<QCheckBox *, const char *>> sampleChecks() const;
    void loadVlmChoices();
    void saveVlmChoices() const;
    // Greys out what the chosen model cannot be taught.
    void updateModelChoices();
    void updateVlmNote();
    void suggestSplit();
    void fitHeight();

    QLabel *m_taskLabel = nullptr;
    QLabel *m_emptyFramesLabel = nullptr;
    QGroupBox *m_vlmBox;
    QCheckBox *m_vlmDetectAll;
    QCheckBox *m_vlmDetectClass;
    QSpinBox *m_vlmAbsent;
    QCheckBox *m_vlmSegment;
    QCheckBox *m_vlmKeypoints;
    QCheckBox *m_vlmCaptions;
    QCheckBox *m_vlmQuestions;
    QCheckBox *m_vlmOcr;
    QCheckBox *m_vlmRegionText;
    QCheckBox *m_vlmRegionCaptions;
    QGroupBox *m_boxesBox;       // questions and phrases made from the boxes
    QCheckBox *m_askPresent;
    QCheckBox *m_askCount;
    QCheckBox *m_askList;
    QCheckBox *m_askSide;
    QCheckBox *m_askPlace;
    QCheckBox *m_askPhrases;
    QSpinBox *m_askPerImage;
    QCheckBox *m_askEnglish;
    QCheckBox *m_askHindi;
    QPushButton *m_wordsButton;
    QPushButton *m_checkButton;
    QCheckBox *m_vlmUnreviewed;
    QCheckBox *m_vlmScript;
    QCheckBox *m_vlmOthers;      // files for LLaMA-Factory and ms-swift
    QCheckBox *m_vlmChats;
    QCheckBox *m_vlmEvents;
    QWidget *m_clipRow = nullptr;
    QDoubleSpinBox *m_clipRate;
    QSpinBox *m_clipFrames;
    bool m_hasMedia = false;
    QSpinBox *m_everyNth;
    QComboBox *m_imageSize;
    QComboBox *m_parts;
    QWidget *m_seesRow = nullptr;
    QLabel *m_seesLabel = nullptr;
    QLabel *m_vlmNote;
    bool m_maskEncoderAvailable = false;
    int m_framesWithShapes = 0;
    int m_framesComplete = 0;   // among those
    int m_draftTexts = 0;
};

#endif // EXPORTDATASETDIALOG_H
