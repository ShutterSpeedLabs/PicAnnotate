#ifndef EXPORTDATASETDIALOG_H
#define EXPORTDATASETDIALOG_H

#include <QDialog>

#include "../io/datasetformat.h"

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

    // Whether PaliGemma's mask encoder is set up; without it the dialog says
    // that segmentation samples will be skipped.
    void setMaskEncoderAvailable(bool available);

    void accept() override;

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
    QPushButton *m_exportButton = nullptr;

    // ---- PaliGemma / Gemma 4 ----------------------------------------------------
    bool isVlmFormat() const;
    void loadVlmChoices();
    void saveVlmChoices() const;
    void updateVlmNote();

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
    QCheckBox *m_vlmScript;
    QLabel *m_vlmNote;
    bool m_maskEncoderAvailable = false;
};

#endif // EXPORTDATASETDIALOG_H
