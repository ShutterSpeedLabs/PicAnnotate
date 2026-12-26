#ifndef EXPLORERWINDOW_H
#define EXPLORERWINDOW_H

#include "gallery.h"

#include "../ai/imageindex.h"
#include "../ai/modelspec.h"
#include "../core/datasetchange.h"
#include "../core/framequery.h"
#include "../core/projectnotes.h"
#include "../io/datasetstatistics.h"
#include "../io/modelruns.h"
#include "../io/qualitycheck.h"

#include <QDialog>

#include <functional>
#include <memory>
#include <optional>

class BarChart;
class FindingsView;
class HeatMap;
class PairTable;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QTabWidget;
class QTimer;
class QToolButton;
class ScatterMap;
class Thumbnails;
class ScoresPage;
class VlmCheckPage;
class VlmCheckRun;

// Dataset > Explore: the whole dataset at once. Search it, look at all images or objects,
// see which are alike, count what is there and find what is wrong. What is chosen here can
// be tagged, given a class or left out in one step.
class ExplorerWindow : public QDialog
{
    Q_OBJECT
public:
    enum Page { Images, Objects, Map, Statistics, Quality, Scores, AiCheck };

    // What only the main window can do.
    struct Host
    {
        std::function<int(int frame)> predictions;
        // Nothing changes the project while the result lives: for work that reads it on a thread.
        std::function<std::shared_ptr<void>()> holdStill;
        // Images that fit a phrase best.
        std::function<void(const QString &phrase, const std::function<void(const QSet<int> &, const QString &error)> &)> like;
        // What CLIP makes of the images, or of these objects.
        std::function<void(const QVector<SimilarImages::Object> &, const std::function<void(const ImageIndex *, const QString &error)> &)> look;
        // How many images or objects were changed.
        std::function<int(const DatasetChange &)> change;
        std::function<void(const ProjectNotes &)> setNotes;
        std::function<void()> findMistakes;
        std::function<QString(const QString &title, const QString &label, const QStringList &known)> askText;
        VlmCheckRun *vlm = nullptr;
        // For the scores: has a model look, and what waits as predictions.
        std::function<void(ModelTask, const QList<int> &, const std::function<void(const ModelRun &, const QString &error)> &)> scoreRun;
        std::function<ProjectPredictions()> allPredictions;
        std::function<const ImageIndex *()> index;
    };

    ExplorerWindow(const Project &project, const Host &host, QWidget *parent = nullptr);

    void showPage(Page page);
    void setSearch(const QString &text);
    // Shows these images whatever the search says, until it is changed.
    void showThese(const QVector<int> &frames, const QString &title, const QHash<int, QString> &notes = {});

    // Something in the project changed: painted anew now. Numbers are only marked as old, and
    // counted anew when their page is opened or somebody asks for it: counting reads the
    // project on a thread, which must not happen while the main window is being worked in.
    void projectChanged();

    QList<int> foundFrames() const { return m_frames; }
    const std::optional<QualityCheck::Result> &quality() const { return m_quality; }
    void checkQuality();

signals:
    void opened(int frame, const QString &shape);
    void showOnlyRequested(const QList<int> &frames, const QString &title);

protected:
    void showEvent(QShowEvent *event) override;

private:
    QWidget *buildMap();
    QWidget *buildStatistics();
    QWidget *buildQuality();
    void search();
    void runSearch();
    void showFound();
    void refreshPage();
    void updateActions();
    void drawMap();
    void colorMap();
    void compute();
    void countAgain();
    void showOld();
    void connectFindings(FindingsView *view, bool ofModels);
    void changeChosen(DatasetChange change);
    int apply(const DatasetChange &change);
    void giveClass();
    void setNote(const QString &text);
    QStringList knownTags() const;
    void fillSaved();
    void saveReport();

    // What is chosen on the page that is shown: images, and objects where it has those.
    struct Chosen
    {
        QList<int> frames;
        QVector<QPair<int, QString>> objects;
    };
    Chosen chosen() const;

    const Project &m_project;
    Host m_host;
    Thumbnails *m_thumbnails;

    FrameQuery m_query;
    QHash<QString, QSet<int>> m_like;
    QHash<int, QSet<QString>> m_findingsByFrame;
    QList<int> m_frames;
    std::optional<QPair<QVector<int>, QString>> m_these;
    QVector<GalleryItem> m_mapItems;
    std::optional<QualityCheck::Result> m_quality;
    DatasetStatistics::Result m_statistics;
    bool m_statisticsOld = true;
    bool m_counting = false;
    bool m_foundOld = true;

    QLineEdit *m_search;
    QToolButton *m_saved;
    QToolButton *m_help;
    QLabel *m_count;
    QToolButton *m_clear;
    QWidget *m_oldRow;      // the numbers of this page are not of today's labels
    QLabel *m_oldNote;
    QTabWidget *m_pages;
    GalleryView *m_images;
    GalleryView *m_objects;
    QComboBox *m_order;
    QCheckBox *m_labels;
    QSlider *m_size;

    ScatterMap *m_map;
    QComboBox *m_mapOf;
    QComboBox *m_colorBy;
    QPushButton *m_draw;
    QLabel *m_legend;
    QLabel *m_hovered;

    QLabel *m_summary;
    QWidget *m_charts;
    QVector<BarChart *> m_bars;
    QComboBox *m_heatOf;
    HeatMap *m_heat;
    QLabel *m_heatNote;
    PairTable *m_pairs;

    QComboBox *m_strict;
    QCheckBox *m_ofImages;
    QCheckBox *m_ofLabels;
    QPushButton *m_check;
    QPushButton *m_report;
    QLabel *m_checked;
    FindingsView *m_findings;
    VlmCheckPage *m_ai = nullptr;
    ScoresPage *m_scores = nullptr;
    QHash<int, QString> m_notes;        // below the images of showThese()

    QWidget *m_actions;
    QLabel *m_chosen;
    QPushButton *m_tag;
    QPushButton *m_untag;
    QPushButton *m_class;
    QToolButton *m_part;
    QPushButton *m_leaveOut;
    QPushButton *m_takeBack;
    QPushButton *m_only;
    QTimer *m_later;
};

#endif // EXPLORERWINDOW_H
