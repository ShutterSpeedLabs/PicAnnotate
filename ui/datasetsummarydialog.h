#ifndef DATASETSUMMARYDIALOG_H
#define DATASETSUMMARYDIALOG_H

#include "../io/datasetdetector.h"
#include "../io/datasetlayout.h"
#include "../io/layoutadvice.h"

#include <QDialog>
#include <QImage>
#include <QRectF>

#include <atomic>
#include <memory>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

// What a folder was recognised as, before it is opened: the kind of dataset, how
// many images and labels, and the classes. The labels have been read by then, so
// the numbers are what will be opened. Another set of labels, or another version
// of the images, can be chosen when there are several.
//
// What a dataset does not say itself is asked here: what its classes are called, with
// examples of each, what an empty label file means, and what a recording is. All of it can be
// remembered as a configuration (see DatasetLayout), which is then used by itself for folders
// that are laid out alike.
class DatasetSummaryDialog : public QDialog
{
    Q_OBJECT
public:
    // `sources` from the detector; `first` is the one to start with.
    DatasetSummaryDialog(const DatasetDetector::Result &found, int first, const QString &openText,
                         QWidget *parent = nullptr);
    ~DatasetSummaryDialog() override;

    // Reads the first source. False when the user cancelled that: nothing to show.
    bool readFirst();
    // The configuration in use says that such a folder is opened at once, and nothing in it is new.
    bool opensAtOnce() const;

    // The choice, already read.
    ImportedDataset dataset() const;
    const IoReport &report() const { return m_report; }
    const DatasetSource &source() const { return m_found.sources.at(m_shown); }

    void accept() override;

private:
    bool read(int source, const QString &version);
    void choose(int source, const QString &version);
    void showChoice();
    // What the dataset leaves to choose before it is read, such as its cameras.
    void showOffers();
    QVector<ImportChoice> offersNow() const;
    bool offersChanged() const;
    void showLayout(const DatasetLayout &layout);
    // The saved configuration with this number, or none for -1.
    void useSaved(int index);
    DatasetLayout layoutNow() const;
    void showRemember();
    // The window for a format of its own. False when it was cancelled.
    bool setUpFormat();
    bool isKnown(const DatasetSource &source) const;    // a format that was saved

    enum class Origin { Found, Typed, Text, Guess };
    void setNames(const QMap<int, QString> &byNumber, Origin origin, const QString &from);
    void setName(int row, const QString &name, Origin origin, const QString &from);
    int rowOf(int number) const;
    void showExamples();
    void readTexts();
    void guessNames();
    void takeWords();
    void say(const QString &text);
    // Runs on a thread; `done` afterwards here, unless the window has gone or has gone on to
    // something else.
    void inBackground(const std::function<void(const std::shared_ptr<std::atomic_bool> &stop)> &work, const std::function<void()> &done);
    void stopWork();
    static QString sourceTitle(const DatasetSource &source);

    DatasetDetector::Result m_found;
    int m_shown = 0;
    QVector<ImportChoice> m_readWith;             // what was chosen when it was read
    ImportedDataset m_dataset;
    IoReport m_report;
    DatasetLayout m_here;                          // how it is laid out
    QVector<DatasetLayout> m_saved;
    std::optional<DatasetLayout> m_given;          // that came with the dataset; the last of m_saved
    int m_used = -1;                               // which of them is in use
    DatasetLayout m_start;                         // what the window showed at first, to see changes
    QVector<LayoutAdvice::SeriesChoice> m_series;
    QMap<int, QVector<QImage>> m_examples;         // by class id
    std::shared_ptr<std::atomic_bool> m_stop = std::make_shared<std::atomic_bool>(false);
    bool m_filling = false;
    int m_offered = -1;                            // to be remembered: 0 as new, else m_used + 1

    QFormLayout *m_form;
    QComboBox *m_layoutCombo;
    QTableWidget *m_table;
    QPushButton *m_guess;
    QComboBox *m_emptyCombo;
    QComboBox *m_seriesCombo;
    QLineEdit *m_words;
    QPushButton *m_take;
    QLabel *m_said;
    QCheckBox *m_remember;
    QLineEdit *m_name;
    QCheckBox *m_beside;                           // also keep it beside the folder
    QCheckBox *m_atOnce;
    QPushButton *m_format;

    QComboBox *m_sourceCombo;
    QWidget *m_offers;
    QPushButton *m_readAgain;
    QLabel *m_versionLabel;
    QComboBox *m_versionCombo;
    QLabel *m_images;
    QLabel *m_labels;
    QLabel *m_classes;
    QPlainTextEdit *m_notes;
    QPushButton *m_openButton;
};

#endif // DATASETSUMMARYDIALOG_H
