#ifndef DATASETSUMMARYDIALOG_H
#define DATASETSUMMARYDIALOG_H

#include "../io/datasetdetector.h"

#include <QDialog>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;

// What a folder was recognised as, before it is opened: the kind of dataset, how
// many images and labels, and the classes. The labels have been read by then, so
// the numbers are what will be opened. Another set of labels, or another version
// of the images, can be chosen when there are several.
class DatasetSummaryDialog : public QDialog
{
    Q_OBJECT
public:
    // `sources` from the detector; `first` is the one to start with.
    DatasetSummaryDialog(const DatasetDetector::Result &found, int first, const QString &openText,
                         QWidget *parent = nullptr);

    // Reads the first source. False when the user cancelled that: nothing to show.
    bool readFirst();

    // The choice, already read.
    const ImportedDataset &dataset() const { return m_dataset; }
    const IoReport &report() const { return m_report; }
    const DatasetSource &source() const { return m_found.sources.at(m_shown); }

private:
    bool read(int source, const QString &version);
    void choose(int source, const QString &version);
    void showChoice();
    static QString sourceTitle(const DatasetSource &source);

    DatasetDetector::Result m_found;
    int m_shown = 0;
    ImportedDataset m_dataset;
    IoReport m_report;

    QComboBox *m_sourceCombo;
    QLabel *m_versionLabel;
    QComboBox *m_versionCombo;
    QLabel *m_images;
    QLabel *m_labels;
    QLabel *m_classes;
    QPlainTextEdit *m_notes;
    QPushButton *m_openButton;
};

#endif // DATASETSUMMARYDIALOG_H
