#include "scorespage.h"

#include "charts.h"
#include "progressrunner.h"
#include "recentpaths.h"

#include "../ai/scorerun.h"
#include "../core/project.h"
#include "../io/leastsure.h"
#include "filechooser.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

using DetectionScores::ClassScore;
using DetectionScores::Mistake;

namespace {

QString written(double value)
{
    return value < 0.0 ? QStringLiteral("–") : QString::number(100.0 * value, 'f', 1);
}

QTableWidgetItem *cell(const QString &text, double value = 0.0)
{
    auto *item = new QTableWidgetItem;
    item->setText(text);
    item->setData(Qt::UserRole, value);
    item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    return item;
}

} // namespace

ScoresPage::ScoresPage(const Project &project, const Host &host, QWidget *parent)
    : QWidget(parent)
    , m_project(project)
    , m_host(host)
    , m_runs(new QComboBox(this))
    , m_others(new QComboBox(this))
    , m_new(new QToolButton(this))
    , m_remove(new QPushButton(tr("Remove"), this))
    , m_outlines(new QCheckBox(tr("Compare outlines"), this))
    , m_overlap(new QDoubleSpinBox(this))
    , m_threshold(new QDoubleSpinBox(this))
    , m_searched(new QCheckBox(tr("Only images of the search"), this))
    , m_unsure(new QPushButton(tr("Least Sure Images"), this))
    , m_save(new QPushButton(tr("Save as a Table..."), this))
    , m_note(new QLabel(this))
    , m_summary(new QLabel(this))
    , m_content(new QWidget(this))
    , m_table(new QTableWidget(m_content))
    , m_curve(new CurveChart(m_content))
    , m_mistakes(new BarChart(m_content))
    , m_against(new BarChart(m_content))
    , m_pairs(new PairTable(m_content))
{
    m_runs->setObjectName(QStringLiteral("scoresRun"));
    m_others->setObjectName(QStringLiteral("scoresOther"));
    m_new->setObjectName(QStringLiteral("scoresNew"));
    m_remove->setObjectName(QStringLiteral("scoresRemove"));
    m_overlap->setObjectName(QStringLiteral("scoresOverlap"));
    m_threshold->setObjectName(QStringLiteral("scoresThreshold"));
    m_searched->setObjectName(QStringLiteral("scoresSearched"));
    m_unsure->setObjectName(QStringLiteral("scoresUnsure"));
    m_note->setObjectName(QStringLiteral("scoresNote"));
    m_summary->setObjectName(QStringLiteral("scoresSummary"));
    m_table->setObjectName(QStringLiteral("scoresTable"));
    m_mistakes->setObjectName(QStringLiteral("scoresMistakes"));
    m_against->setObjectName(QStringLiteral("scoresAgainst"));
    m_pairs->setObjectName(QStringLiteral("scoresPairs"));
    for (QComboBox *box : {m_runs, m_others}) {
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        box->setMinimumContentsLength(26);
    }

    m_new->setText(tr("New Run"));
    m_new->setToolTip(tr("Have a model look at the images, or read what another program found"));
    m_new->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(this);
    connect(menu->addAction(tr("With the Detector")), &QAction::triggered, this, [this] { newRun(ModelTask::Detection); });
    connect(menu->addAction(tr("With the Outline Model")), &QAction::triggered, this, [this] { newRun(ModelTask::Segmentation); });
    connect(menu->addAction(tr("By the Names of the Classes")), &QAction::triggered, this, [this] { newRun(ModelTask::TextDetection); });
    menu->addSeparator();
    connect(menu->addAction(tr("From the Predictions That Wait")), &QAction::triggered, this, [this] {
        const ModelRun run = ModelRuns::fromPredictions(m_project, m_host.predictions(), tr("Waiting predictions"));
        if (run.isEmpty())
            setNote(tr("There are no predictions in the project."), true);
        else
            add(run);
    });
    connect(menu->addAction(tr("From a Results File (COCO)...")), &QAction::triggered, this, [this] { fromFile(false); });
    connect(menu->addAction(tr("From a Folder of YOLO .txt Files...")), &QAction::triggered, this, [this] { fromFile(true); });
    m_new->setMenu(menu);

    m_overlap->setRange(0.1, 0.95);
    m_overlap->setSingleStep(0.05);
    m_overlap->setValue(0.5);
    m_overlap->setToolTip(tr("How much a box must cover the label to count as right, for the table of classes and the mistakes. "
                             "AP goes over 0.5 to 0.95 as COCO does."));
    m_threshold->setRange(0.0, 0.99);
    m_threshold->setSingleStep(0.05);
    m_threshold->setSpecialValueText(tr("best"));
    m_threshold->setToolTip(tr("From which score on something counts as found. \"best\" takes the one with the fewest mistakes on both sides (F1)."));
    m_outlines->setToolTip(tr("Pixel by pixel instead of by boxes. Needs a model that gives outlines."));
    m_unsure->setToolTip(tr("The images where this model does not know what it sees. Labelling these teaches it the most; "
                            "images that are nearly the same do not come one after the other."));
    m_remove->setToolTip(tr("Forgets this run. Labels and predictions stay."));

    auto *top = new QHBoxLayout;
    top->addWidget(new QLabel(tr("Model run:"), this));
    top->addWidget(m_runs, 2);
    top->addWidget(m_new);
    top->addWidget(m_remove);
    top->addSpacing(12);
    top->addWidget(new QLabel(tr("Compared with:"), this));
    top->addWidget(m_others, 2);
    auto *second = new QHBoxLayout;
    second->addWidget(new QLabel(tr("Overlap:"), this));
    second->addWidget(m_overlap);
    second->addWidget(new QLabel(tr("Score from:"), this));
    second->addWidget(m_threshold);
    second->addWidget(m_outlines);
    second->addWidget(m_searched);
    second->addStretch();
    second->addWidget(m_unsure);
    second->addWidget(m_save);
    m_note->setWordWrap(true);
    m_summary->setWordWrap(true);

    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->verticalHeader()->hide();
    m_table->setShowGrid(false);
    m_table->setMinimumHeight(220);
    auto *grid = new QGridLayout(m_content);
    grid->setContentsMargins(0, 4, 0, 0);
    grid->addWidget(m_table, 0, 0, 1, 2);
    grid->addWidget(m_curve, 1, 0);
    auto *bars = new QVBoxLayout;
    bars->addWidget(m_mistakes);
    bars->addWidget(m_against);
    bars->addStretch();
    grid->addLayout(bars, 1, 1);
    grid->addWidget(m_pairs, 2, 0, 1, 2, Qt::AlignLeft);
    grid->setRowStretch(3, 1);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(m_content);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addLayout(second);
    layout->addWidget(m_note);
    layout->addWidget(m_summary);
    layout->addWidget(scroll, 1);

    for (QComboBox *box : {m_runs, m_others})
        connect(box, &QComboBox::activated, this, &ScoresPage::compute);
    for (QDoubleSpinBox *box : {m_overlap, m_threshold}) {
        box->setKeyboardTracking(false);
        connect(box, &QDoubleSpinBox::valueChanged, this, &ScoresPage::compute);
    }
    for (QCheckBox *box : {m_outlines, m_searched})
        connect(box, &QCheckBox::toggled, this, &ScoresPage::compute);
    connect(m_remove, &QPushButton::clicked, this, [this] {
        ModelRuns::remove(m_project, m_runs->currentData().toString());
        fillRuns(QString());
        compute();
    });
    connect(m_unsure, &QPushButton::clicked, this, &ScoresPage::leastSure);
    connect(m_save, &QPushButton::clicked, this, [this] {
        const QString path = FileChooser::getSaveFileName(this, tr("Save Scores"), QDir(RecentPaths::dir(RecentPaths::Reports)).filePath(QStringLiteral("scores.csv")),
                                                          tr("Table (*.csv)"));
        if (path.isEmpty() || !m_result)
            return;
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write("\xEF\xBB\xBF" + DetectionScores::toCsv(*m_result)) < 0)
            QMessageBox::warning(this, tr("Save Scores"), tr("Could not write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString()));
        else
            RecentPaths::remember(RecentPaths::Reports, QFileInfo(path).absolutePath());
    });
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &ScoresPage::showCurve);
    connect(m_table, &QTableWidget::cellClicked, this, [this](int row, int column) {
        if (!m_result || row >= m_result->classes.size())
            return;
        const ClassScore &one = m_result->classes.at(row);
        if (column == 7)
            emit imagesWanted(framesOf(*m_result, Mistake::Kind::Missed, one.labelId), tr("%1: not found").arg(one.name), {});
        else if (column == 8)
            emit imagesWanted(framesOf(*m_result, Mistake::Kind::NothingThere, one.labelId), tr("%1: found wrongly").arg(one.name), {});
    });
    connect(m_mistakes, &BarChart::barClicked, this, [this](const DatasetStatistics::Chart &chart, int bar) {
        emit imagesWanted(chart.bars.at(bar).frames, chart.bars.at(bar).name, {});
    });
    connect(m_against, &BarChart::barClicked, this, [this](const DatasetStatistics::Chart &chart, int bar) {
        emit imagesWanted(chart.bars.at(bar).frames, chart.bars.at(bar).name, {});
    });
    connect(m_pairs, &PairTable::cellClicked, this, [this](int row, int column) {
        if (!m_result)
            return;
        const int n = int(m_result->classes.size());
        const int mine = row < n ? m_result->classes.at(row).labelId : -1;
        const int theirs = column < n ? m_result->classes.at(column).labelId : -1;
        QSet<int> frames;
        for (const Mistake &one : std::as_const(m_result->mistakes)) {
            const bool missed = one.kind == Mistake::Kind::Missed;
            const bool other = one.kind == Mistake::Kind::OtherClass;
            if (missed ? (column == n && one.labelId == mine)
                       : other ? (one.labelId == mine && one.found.labelId == theirs) : (row == n && one.found.labelId == theirs))
                frames.insert(one.frame);
        }
        if (row == column) {
            // Right ones are no mistakes: every image with a label of the class.
            for (int frame : std::as_const(m_result->frames)) {
                const QVector<AnnoShape> shapes = m_project.resolvedShapes(frame);
                if (std::any_of(shapes.begin(), shapes.end(), [mine](const AnnoShape &shape) { return shape.labelId() == mine; }))
                    frames.insert(frame);
            }
        }
        QVector<int> sorted(frames.begin(), frames.end());
        std::sort(sorted.begin(), sorted.end());
        const auto name = [this, n](int i) { return i < n ? m_result->classes.at(i).name : tr("nothing"); };
        emit imagesWanted(sorted, tr("labelled %1, found %2").arg(name(row), name(column)), {});
    });
    setNote(QString());
    m_content->hide();
}

void ScoresPage::setNote(const QString &text, bool problem)
{
    m_note->setText(problem ? QStringLiteral("<span style='color:#f0b95a'>%1</span>").arg(text.toHtmlEscaped()) : text);
    m_note->setVisible(!text.isEmpty());
}

void ScoresPage::fillRuns(const QString &chosen)
{
    const QString other = m_others->currentData().toString();
    m_runs->clear();
    m_others->clear();
    m_others->addItem(tr("(nothing)"));
    for (const ModelRun &run : ModelRuns::list(m_project)) {
        const QString text = tr("%1, %2, %n image(s)", nullptr, int(run.frames.size())).arg(run.name, QLocale().toString(run.when.toLocalTime(), QLocale::ShortFormat));
        m_runs->addItem(text, run.id);
        m_others->addItem(text, run.id);
    }
    m_runs->setCurrentIndex(std::max(m_runs->count() > 0 ? 0 : -1, m_runs->findData(chosen)));
    m_others->setCurrentIndex(std::max(0, m_others->findData(other)));
    m_listed = true;
}

void ScoresPage::add(ModelRun run)
{
    if (!ModelRuns::save(m_project, &run))
        setNote(tr("This run could not be kept: the cache folder cannot be written."), true);
    fillRuns(run.id);
    compute();
}

void ScoresPage::projectChanged()
{
    m_old = true;
}

void ScoresPage::refresh()
{
    if (!m_listed)
        fillRuns(QString());
    if (m_old)
        compute();
}

void ScoresPage::newRun(ModelTask task)
{
    const QList<int> searched = m_host.searched();
    QMessageBox box(QMessageBox::Question, tr("New Run"), tr("Which images should the model look at?"), QMessageBox::Cancel, this);
    const QList<int> labelled = ScoreRun::framesToScore(m_project);
    QPushButton *all = box.addButton(tr("The %n Labelled", nullptr, int(labelled.size())), QMessageBox::AcceptRole);
    QPushButton *found = searched.size() < m_project.frameCount() ? box.addButton(tr("The %n of the Search", nullptr, int(searched.size())), QMessageBox::AcceptRole)
                                                                  : nullptr;
    QPushButton *every = box.addButton(tr("All %1").arg(m_project.frameCount()), QMessageBox::AcceptRole);
    all->setEnabled(!labelled.isEmpty());
    box.setInformativeText(tr("Scores need labelled images. To find the images it is least sure of, let it look at those without labels too."));
    box.setObjectName(QStringLiteral("scoresWhich"));
    box.exec();
    QList<int> frames;
    if (box.clickedButton() == all) {
        frames = labelled;
    } else if (found && box.clickedButton() == found) {
        frames = searched;
    } else if (box.clickedButton() == every) {
        for (int i = 0; i < m_project.frameCount(); ++i)
            frames.append(i);
    } else {
        return;
    }
    m_host.run(task, frames, [this](const ModelRun &run, const QString &error) {
        // What was looked at before a problem came up is worth its scores.
        if (!run.isEmpty())
            add(run);
        if (!error.isEmpty())
            setNote(run.isEmpty() ? error : tr("%1 Only %2 of the images were looked at.").arg(error).arg(run.frames.size()), true);
    });
}

void ScoresPage::fromFile(bool folder)
{
    const QString start = RecentPaths::dir(RecentPaths::Reports);
    const QString path = folder ? FileChooser::getExistingDirectory(this, tr("Folder of Results"), start)
                                : FileChooser::getOpenFileName(this, tr("Results File"), start, tr("COCO results (*.json)"));
    if (path.isEmpty())
        return;
    ModelRun run;
    QString error;
    QStringList notes;
    run.found = DetectionScores::read(m_project, path, &run.frames, &error, &notes);
    if (!error.isEmpty()) {
        setNote(error, true);
        return;
    }
    RecentPaths::remember(RecentPaths::Reports, QFileInfo(path).absolutePath());
    run.name = QFileInfo(path).completeBaseName();
    run.outlines = std::any_of(run.found.cbegin(), run.found.cend(), [](const DetectionScores::Found &one) { return one.outline.size() >= 3; });
    add(run);
    if (!notes.isEmpty() && m_note->text().isEmpty())
        setNote(notes.join(QLatin1Char(' ')));
}

void ScoresPage::compute()
{
    m_old = false;
    emit workedOut();
    m_result.reset();
    m_other.reset();
    const QString id = m_runs->currentData().toString();
    const QString other = m_others->currentData().toString();
    m_run = ModelRuns::load(m_project, id);
    m_otherRun = other.isEmpty() || other == id ? ModelRun() : ModelRuns::load(m_project, other);
    m_unsure->setEnabled(!m_run.isEmpty());
    m_remove->setEnabled(!m_run.isEmpty());
    m_outlines->setEnabled(m_run.outlines);
    if (m_run.isEmpty()) {
        setNote(tr("Scores say how good a model is on your images. Choose <b>New Run</b>: the model looks at the labelled images, and what it "
                   "finds is compared with your labels."));
        show();
        return;
    }
    QList<int> frames = ScoreRun::framesToScore(m_project);
    const auto keep = [&frames](const QList<int> &wanted) {
        const QSet<int> set(wanted.begin(), wanted.end());
        frames.removeIf([&set](int frame) { return !set.contains(frame); });
    };
    keep(m_run.frames);
    if (!m_otherRun.isEmpty())
        keep(m_otherRun.frames);
    if (m_searched->isChecked())
        keep(m_host.searched());
    if (frames.isEmpty()) {
        setNote(tr("None of the images of this run is labelled%1, so there is nothing to compare it with. <b>Least Sure Images</b> shows which to label first.")
                    .arg(m_searched->isChecked() || !m_otherRun.isEmpty() ? tr(" and chosen here") : QString()));
        show();
        return;
    }
    DetectionScores::Options options;
    options.overlap = m_overlap->value();
    options.threshold = m_threshold->value() > 0.0 ? m_threshold->value() : -1.0;
    options.byOutline = m_outlines->isEnabled() && m_outlines->isChecked();
    // Two models are compared by the classes that both know.
    options.classes = m_run.known;
    if (!m_otherRun.isEmpty() && !m_otherRun.known.isEmpty())
        options.classes = options.classes.isEmpty() ? m_otherRun.known : options.classes & m_otherRun.known;
    const std::shared_ptr<void> still = m_host.holdStill();
    DetectionScores::Result first, second;
    ProgressRunner::run(this, tr("Scores"), tr("Comparing: %1 of %2"), [&](const ProgressRunner::Progress &progress) {
        options.progress = progress;
        first = DetectionScores::compute(m_project, m_run.found, frames, options);
        if (first.finished && !m_otherRun.isEmpty())
            second = DetectionScores::compute(m_project, m_otherRun.found, frames, options);
    });
    if (first.finished)
        m_result = first;
    if (second.finished)
        m_other = second;
    setNote(QString());
    show();
}

QVector<int> ScoresPage::framesOf(const DetectionScores::Result &result, Mistake::Kind kind, int labelId) const
{
    QSet<int> frames;
    for (const Mistake &one : result.mistakes) {
        if (one.kind == kind && (labelId == -2 || (kind == Mistake::Kind::NothingThere ? one.found.labelId : one.labelId) == labelId))
            frames.insert(one.frame);
    }
    QVector<int> sorted(frames.begin(), frames.end());
    std::sort(sorted.begin(), sorted.end());
    return sorted;
}

void ScoresPage::show()
{
    m_content->setVisible(m_result.has_value());
    m_summary->setVisible(m_result.has_value());
    m_save->setEnabled(m_result.has_value());
    if (!m_result)
        return;
    const DetectionScores::Result &r = *m_result;

    // ---- in short -----------------------------------------------------------------------
    const auto tile = [this](const QString &name, double DetectionScores::Result::*value, const QString &hint) {
        const double a = m_result.value().*value;
        QString text = QStringLiteral("<td style='padding-right:22px' title='%3'><span style='color:#9aa3af'>%1</span><br><span style='font-size:17px'><b>%2</b></span>")
                           .arg(name, written(a), hint);
        if (m_other) {
            const double b = m_other.value().*value;
            text += QStringLiteral(" <span style='color:#9aa3af'>/ %1</span>").arg(written(b));
        }
        return text + QStringLiteral("</td>");
    };
    using R = DetectionScores::Result;
    QString text = QStringLiteral("<table><tr>") + tile(tr("AP (mAP)"), &R::ap, tr("overlap 0.5 to 0.95")) + tile(tr("AP50"), &R::ap50, tr("overlap 0.5"))
                   + tile(tr("AP75"), &R::ap75, tr("overlap 0.75")) + tile(tr("Small"), &R::small, tr("up to 32 x 32 pixels"))
                   + tile(tr("Middle"), &R::medium, tr("up to 96 x 96 pixels")) + tile(tr("Large"), &R::large, QString()) + QStringLiteral("</tr></table>");
    text += tr("%n image(s)", nullptr, r.images) + tr(", %n label(s)", nullptr, r.labelled)
            + tr(". Counted as found from a score of %1.").arg(r.threshold, 0, 'f', 2);
    if (m_other)
        text += QLatin1Char(' ') + tr("The second number is that of %1, which counts from %2.").arg(m_otherRun.name.toHtmlEscaped()).arg(m_other->threshold, 0, 'f', 2);
    if (!r.notKnown.isEmpty())
        text += QStringLiteral("<br>") + tr("Not in the scores, as the model does not know them: %1.").arg(r.notKnown.join(QStringLiteral(", ")).toHtmlEscaped());
    m_summary->setText(text);

    // ---- by class -------------------------------------------------------------------------
    QStringList heads{tr("Class"), tr("Labels"), tr("AP"), tr("AP50"), tr("AP75"), tr("Precision"), tr("Recall"), tr("Missed"), tr("Wrong"), tr("Best score")};
    if (m_other)
        heads << tr("AP of the other") << tr("Difference");
    m_table->clear();
    m_table->setColumnCount(int(heads.size()));
    m_table->setHorizontalHeaderLabels(heads);
    m_table->setRowCount(int(r.classes.size()));
    for (int row = 0; row < r.classes.size(); ++row) {
        const ClassScore &one = r.classes.at(row);
        auto *name = new QTableWidgetItem(one.name);
        name->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        name->setData(Qt::DecorationRole, one.color);
        m_table->setItem(row, 0, name);
        m_table->setItem(row, 1, cell(QLocale().toString(one.labelled)));
        m_table->setItem(row, 2, cell(written(one.ap)));
        m_table->setItem(row, 3, cell(written(one.ap50)));
        m_table->setItem(row, 4, cell(written(one.ap75)));
        m_table->setItem(row, 5, cell(written(one.precisionThere())));
        m_table->setItem(row, 6, cell(written(one.recallThere())));
        m_table->setItem(row, 7, cell(QString::number(one.missed)));
        m_table->setItem(row, 8, cell(QString::number(one.wrong)));
        m_table->item(row, 7)->setToolTip(tr("Click to see the images"));
        m_table->item(row, 8)->setToolTip(tr("Click to see the images"));
        m_table->setItem(row, 9, cell(QString::number(one.bestThreshold, 'f', 2)));
        if (m_other) {
            const ClassScore *there = m_other->of(one.labelId);
            const double ap = there ? there->ap : -1.0;
            m_table->setItem(row, 10, cell(written(ap)));
            m_table->setItem(row, 11, cell(ap < 0.0 || one.ap < 0.0 ? QStringLiteral("–") : QStringLiteral("%1%2").arg(one.ap >= ap ? QStringLiteral("+") : QString()).arg(100.0 * (one.ap - ap), 0, 'f', 1)));
        }
    }
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    if (!r.classes.isEmpty())
        m_table->selectRow(0);
    showCurve();

    // ---- kinds of mistakes ------------------------------------------------------------------
    DatasetStatistics::Chart chart;
    chart.id = QStringLiteral("mistakes");
    chart.title = tr("Mistakes");
    chart.note = tr("Click a bar for its images.");
    chart.ordered = true;
    const std::pair<Mistake::Kind, QString> kinds[] = {
        {Mistake::Kind::Missed, tr("Not found")},
        {Mistake::Kind::OtherClass, tr("Taken for another class")},
        {Mistake::Kind::Place, tr("Box fits badly")},
        {Mistake::Kind::Doubled, tr("Found twice")},
        {Mistake::Kind::NothingThere, tr("Nothing labelled there")},
    };
    for (const auto &[kind, name] : kinds)
        chart.bars.append({name, r.count(kind), framesOf(r, kind), QColor()});
    m_mistakes->setChart(chart);

    m_against->setVisible(m_other.has_value());
    if (m_other) {
        const QHash<int, int> mine = r.mistakesByFrame();
        const QHash<int, int> theirs = m_other->mistakesByFrame();
        QVector<int> both, onlyMine, onlyTheirs, none;
        for (int frame : r.frames) {
            const bool a = !mine.contains(frame);
            const bool b = !theirs.contains(frame);
            (a && b ? both : a ? onlyMine : b ? onlyTheirs : none).append(frame);
        }
        DatasetStatistics::Chart against;
        against.id = QStringLiteral("against");
        against.title = tr("Images without a mistake");
        against.note = tr("Where one of the two is right and the other is not, looking is worth the most.");
        against.ordered = true;
        against.bars = {{tr("Both"), int(both.size()), both, QColor()},
                        {tr("Only %1").arg(m_run.name), int(onlyMine.size()), onlyMine, QColor()},
                        {tr("Only %1").arg(m_otherRun.name), int(onlyTheirs.size()), onlyTheirs, QColor()},
                        {tr("Neither"), int(none.size()), none, QColor()}};
        m_against->setChart(against);
    }

    // ---- which class is taken for which --------------------------------------------------------
    QStringList names;
    for (const ClassScore &one : r.classes)
        names << one.name;
    names << tr("nothing");
    const QVector<QVector<int>> table = r.table;
    m_pairs->setTable(names, names, table, [names, table](int row, int column) {
        const int n = table.value(row).value(column);
        if (row == column)
            return tr("%n of %1 found right", nullptr, n).arg(names.at(row));
        if (row == names.size() - 1)
            return tr("%1 found %n time(s) where nothing is labelled", nullptr, n).arg(names.at(column));
        if (column == names.size() - 1)
            return tr("%n of %1 not found", nullptr, n).arg(names.at(row));
        return tr("%n of %1 taken for %2", nullptr, n).arg(names.at(row), names.at(column));
    });
}

void ScoresPage::showCurve()
{
    if (!m_result)
        return;
    const int row = m_table->currentRow();
    if (row < 0 || row >= m_result->classes.size())
        return;
    const ClassScore &one = m_result->classes.at(row);
    QVector<CurveChart::Curve> curves{{m_run.name, ChartColors::kind(0), one.precision, one.recallThere()}};
    if (m_other) {
        if (const ClassScore *there = m_other->of(one.labelId))
            curves.append({m_otherRun.name, ChartColors::kind(1), there->precision, there->recallThere()});
    }
    m_curve->setCurves(tr("%1: how many are right, for how many are found").arg(one.name), tr("recall"), tr("precision"), curves);
}

void ScoresPage::leastSure()
{
    if (m_run.isEmpty())
        return;
    QList<int> frames;
    for (int frame : std::as_const(m_run.frames)) {
        const FrameAnnotations &stored = m_project.annotationsAt(frame);
        if (m_project.resolvedShapes(frame).isEmpty() && !stored.boxesComplete() && !stored.isLeftOut())
            frames.append(frame);
    }
    const bool unlabelled = !frames.isEmpty();
    if (!unlabelled)
        frames = m_run.frames;
    const double threshold = m_result ? m_result->threshold : 0.4;
    const ImageIndex *index = m_host.index ? m_host.index() : nullptr;
    std::function<double(int, int)> alike;
    if (index) {
        // CLIP finds any two street scenes somewhat alike; from 0.8 on it is the same scene.
        QHash<int, QVector<float>> vectors;
        for (int frame : std::as_const(frames))
            vectors.insert(frame, index->vectorOf(frame));
        alike = [vectors](int a, int b) {
            const QVector<float> x = vectors.value(a), y = vectors.value(b);
            if (x.isEmpty() || x.size() != y.size())
                return 0.0;
            double sum = 0.0;
            for (qsizetype i = 0; i < x.size(); ++i)
                sum += double(x.at(i)) * double(y.at(i));
            return (sum - 0.8) / 0.2;
        };
    }
    const QVector<LeastSure::Image> ordered = LeastSure::order(m_project, m_run.found, frames, threshold, alike);
    QVector<int> list;
    QHash<int, QString> notes;
    for (const LeastSure::Image &image : ordered) {
        if (image.unsure < 0.05 || list.size() >= 300)
            break;
        list.append(image.frame);
        notes.insert(image.frame, image.why);
    }
    if (list.isEmpty()) {
        setNote(tr("The model is sure about everything on these images."), true);
        return;
    }
    emit imagesWanted(list, unlabelled ? tr("Images without labels that %1 is least sure of").arg(m_run.name)
                                       : tr("Images that %1 is least sure of").arg(m_run.name), notes);
}
