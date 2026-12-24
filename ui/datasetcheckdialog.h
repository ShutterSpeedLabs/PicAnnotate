#ifndef DATASETCHECKDIALOG_H
#define DATASETCHECKDIALOG_H

#include "../io/datasetcheck.h"

#include <QDialog>

#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;
class QTabWidget;

// Shows what DatasetCheck found: the findings with the images they are about,
// and what the export would write, with examples. Stays open beside the main
// window, so that the images can be put right one after another.
class DatasetCheckDialog : public QDialog
{
    Q_OBJECT
public:
    using Runner = std::function<DatasetCheck::Result(const DatasetCheck::Options &)>;
    using PathOf = std::function<QString(int frame)>;

    // `runner` does the checking, `pathOf` names a frame's image file.
    DatasetCheckDialog(const Runner &runner, const PathOf &pathOf, QWidget *parent = nullptr);

    // What to look at; the model and its size are chosen here, unless `model` says.
    void setExporting(const ExportOptions &exporting, const VlmFormat::Model *model = nullptr);
    void check();
    const DatasetCheck::Result &result() const { return m_result; }

    // Something was edited since the check, so what is shown may no longer hold.
    void setOutdated();

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

signals:
    // `shapes`: the ones on it that the finding is about, if any.
    void frameRequested(int frame, const QVector<int> &shapes);
    // Pairs of (training, held-out) images: the second is to be trained on too.
    void moveToTrainingRequested(const QVector<QPair<int, int>> &pairs);

private:
    void showResult();
    void showSummary();
    void showFinding();
    void showFrames();
    void showSamples();
    void preview(QLabel *label, int frame);
    QString nameOf(int frame) const;

    Runner m_runner;
    PathOf m_pathOf;
    DatasetCheck::Options m_options;
    DatasetCheck::Result m_result;
    bool m_outdated = false;
    bool m_placed = false;

    QComboBox *m_model;
    QCheckBox *m_compare;
    QLabel *m_summary;
    QTabWidget *m_tabs;
    QListWidget *m_findings;
    QLabel *m_detail;
    QLabel *m_framesTitle;
    QListWidget *m_frames;
    QLabel *m_left;
    QLabel *m_right;
    QPushButton *m_move;
    QTableWidget *m_samples;
    QPlainTextEdit *m_examples;
};

#endif // DATASETCHECKDIALOG_H
