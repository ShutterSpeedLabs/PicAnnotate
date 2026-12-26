#include "screensdialog.h"

#include "progressrunner.h"
#include "recentpaths.h"
#include "screendesigner.h"
#include "serverchooser.h"

#include "../ai/answerrun.h"
#include "../core/project.h"
#include "../io/imagepairs.h"
#include "../io/screenexport.h"
#include "filechooser.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QUuid>
#include <QVBoxLayout>

ScreensDialog::ScreensDialog(const Host &host, QWidget *parent)
    : QDialog(parent)
    , m_host(host)
    , m_tabs(new QTabWidget(this))
{
    setWindowTitle(tr("Labelling Screens"));
    setObjectName(QStringLiteral("screensDialog"));
    m_tabs->setObjectName(QStringLiteral("screensTabs"));
    m_tabs->addTab(screensPage(), tr("Screens"));
    m_tabs->addTab(pairsPage(), tr("Second Images"));
    m_tabs->addTab(comparisonsPage(), tr("Better Answers"));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_tabs, 1);
    layout->addWidget(buttons);
    for (QPushButton *button : findChildren<QPushButton *>())
        button->setAutoDefault(false);
    resize(680, 460);
    refresh();
}

void ScreensDialog::showPage(int page)
{
    m_tabs->setCurrentIndex(page);
}

void ScreensDialog::changed()
{
    if (m_host.changed)
        m_host.changed();
}

// ---- screens ----------------------------------------------------------------------------------

QWidget *ScreensDialog::screensPage()
{
    auto *page = new QWidget(this);
    auto *intro = new QLabel(tr("A screen has an image, a pair of images or a piece of video, with your own questions beside it. Build one from parts, or start with one that is ready."), page);
    intro->setWordWrap(true);
    m_table = new QTableWidget(0, 3, page);
    m_table->setObjectName(QStringLiteral("screensTable"));
    m_table->setHorizontalHeaderLabels({tr("Screen"), tr("Goes through"), tr("Answered")});
    m_table->verticalHeader()->hide();
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    auto *add = new QPushButton(tr("New"), page);
    add->setObjectName(QStringLiteral("screenNew"));
    auto *menu = new QMenu(add);
    for (const Screen &one : Screen::ready())
        menu->addAction(one.name, this, [this, one] { design(one, true); });
    menu->addSeparator();
    menu->addAction(tr("Empty"), this, [this] {
        Screen empty;
        empty.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        empty.name = tr("My screen");
        design(empty, true);
    });
    add->setMenu(menu);
    auto *open = new QPushButton(tr("Open"), page), *change = new QPushButton(tr("Design..."), page), *copy = new QPushButton(tr("Copy"), page), *save = new QPushButton(tr("Save Answers..."), page),
         *remove = new QPushButton(tr("Delete"), page);
    open->setObjectName(QStringLiteral("screenOpenIt"));
    m_needScreen = {open, change, copy, save, remove};
    auto *row = new QHBoxLayout;
    for (QPushButton *button : {open, add, change, copy, save, remove})
        row->addWidget(button);
    auto *layout = new QVBoxLayout(page);
    layout->addWidget(intro);
    layout->addWidget(m_table, 1);
    layout->addLayout(row);
    const auto use = [this] {
        if (const Screen *screen = std::as_const(*m_host.project).screens().screen(chosen()); screen && m_host.open) {
            const Screen one = *screen;
            m_host.open(one, false);
        }
    };
    connect(open, &QPushButton::clicked, this, use);
    connect(m_table, &QTableWidget::itemDoubleClicked, this, use);
    connect(change, &QPushButton::clicked, this, [this] {
        if (const Screen *screen = std::as_const(*m_host.project).screens().screen(chosen()))
            design(*screen, false);
    });
    connect(copy, &QPushButton::clicked, this, [this] {
        if (const Screen *screen = std::as_const(*m_host.project).screens().screen(chosen())) {
            Screen one = *screen;
            one.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            one.name = tr("%1 (copy)").arg(one.name);
            m_host.project->screens().setScreen(one);
            changed();
            refresh();
        }
    });
    connect(save, &QPushButton::clicked, this, &ScreensDialog::saveAnswers);
    connect(remove, &QPushButton::clicked, this, [this] {
        const Screen *screen = std::as_const(*m_host.project).screens().screen(chosen());
        if (!screen || QMessageBox::question(this, windowTitle(), tr("Delete the screen \"%1\" with its answers? This cannot be undone.").arg(screen->name)) != QMessageBox::Yes)
            return;
        m_host.project->screens().removeScreen(chosen());
        changed();
        refresh();
    });
    connect(m_table, &QTableWidget::itemSelectionChanged, this, [this] {
        for (QPushButton *button : std::as_const(m_needScreen))
            button->setEnabled(!chosen().isEmpty());
    });
    return page;
}

QString ScreensDialog::chosen() const
{
    const QTableWidgetItem *item = m_table->currentRow() < 0 ? nullptr : m_table->item(m_table->currentRow(), 0);
    return item ? item->data(Qt::UserRole).toString() : QString();
}

void ScreensDialog::refresh()
{
    const ScreenBook &book = std::as_const(*m_host.project).screens();
    const QString before = chosen();
    m_table->setRowCount(int(book.screens.size()));
    int row = book.screens.isEmpty() ? -1 : 0;
    int decided = 0;
    for (const Comparison &one : book.comparisons)
        decided += one.isDecided() ? 1 : 0;
    for (int i = 0; i < book.screens.size(); ++i) {
        const Screen &one = book.screens.at(i);
        auto *name = new QTableWidgetItem(one.name);
        name->setData(Qt::UserRole, one.id);
        m_table->setItem(i, 0, name);
        m_table->setItem(i, 1, new QTableWidgetItem(one.unit == Screen::Unit::Images ? tr("images") : one.unit == Screen::Unit::Stretches ? tr("pieces of %1 s").arg(one.seconds) : tr("comparisons")));
        auto *count = new QTableWidgetItem(QString::number(one.unit == Screen::Unit::Comparisons ? decided : int(book.answers.value(one.id).size())));
        count->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_table->setItem(i, 2, count);
        if (one.id == before)
            row = i;
    }
    if (row >= 0)
        m_table->selectRow(row);
    for (QPushButton *button : std::as_const(m_needScreen))
        button->setEnabled(row >= 0);
    m_compared->setText(book.comparisons.isEmpty() ? tr("There are no questions yet.")
                                                   : tr("%1 questions, %2 of them decided. Decide them with a screen that has the part \"Better answer\".").arg(book.comparisons.size()).arg(decided));
    m_save->setEnabled(decided > 0);
    m_deleteAll->setEnabled(!book.comparisons.isEmpty());
}

void ScreensDialog::design(Screen screen, bool isNew)
{
    ScreenDesigner designer(screen, this);
    if (isNew)
        designer.setWindowTitle(tr("Design a New Screen"));
    connect(&designer, &ScreenDesigner::tryRequested, this, [this](const Screen &one) {
        if (m_host.open)
            m_host.open(one, true);
    });
    if (designer.exec() != QDialog::Accepted)
        return;
    takeDesign(designer.screen(), designer.renamed());
}

void ScreensDialog::takeDesign(Screen screen, const QMap<QString, QString> &renamed)
{
    const Screen *stored = std::as_const(*m_host.project).screens().screen(screen.id);
    const Screen before = stored ? *stored : screen;
    const bool cutAnew = before.unit == Screen::Unit::Stretches && screen.unit == Screen::Unit::Stretches && before.seconds != screen.seconds;
    // While it is in use it goes on with the old design, and would keep answers under the old names.
    const bool inUse = (cutAnew || !renamed.isEmpty()) && m_host.close && m_host.close(screen.id);
    if (cutAnew && !std::as_const(*m_host.project).screens().answers.value(screen.id).isEmpty()) {
        QMessageBox box(QMessageBox::Question, windowTitle(),
                        tr("There are answers for pieces of %1 s. With pieces of %2 s all of them count as open again; the old answers come back when the length does.").arg(before.seconds).arg(screen.seconds),
                        QMessageBox::NoButton, this);
        const QPushButton *change = box.addButton(tr("Change the Length"), QMessageBox::AcceptRole);
        QPushButton *leave = box.addButton(tr("Keep %1 s").arg(before.seconds), QMessageBox::RejectRole);
        box.setDefaultButton(leave);
        box.setEscapeButton(leave);
        box.exec();
        if (box.clickedButton() != change)
            screen.seconds = before.seconds;
    }
    ScreenBook &book = m_host.project->screens();
    renameAnswers(&book, screen.id, renamed);
    book.setScreen(screen);
    changed();
    refresh();
    for (int row = 0; row < m_table->rowCount(); ++row) {
        if (m_table->item(row, 0)->data(Qt::UserRole).toString() == screen.id)
            m_table->selectRow(row);
    }
    if (inUse && m_host.open)
        m_host.open(screen, false);
}

void ScreensDialog::renameAnswers(ScreenBook *book, const QString &screen, const QMap<QString, QString> &renamed)
{
    const auto all = book->answers.find(screen);
    if (renamed.isEmpty() || all == book->answers.end())
        return;
    for (QVariantMap &given : *all) {
        const QVariantMap before = given;
        // Also what a deleted question of the same name had left there.
        for (auto it = renamed.cbegin(); it != renamed.cend(); ++it) {
            given.remove(it.key());
            given.remove(it.value());
        }
        for (auto it = renamed.cbegin(); it != renamed.cend(); ++it) {
            if (before.contains(it.key()))
                given.insert(it.value(), before.value(it.key()));
        }
    }
}

void ScreensDialog::saveAnswers()
{
    const Screen *screen = std::as_const(*m_host.project).screens().screen(chosen());
    if (!screen)
        return;
    const QString path = FileChooser::getSaveFileName(this, tr("Save Answers"), RecentPaths::dir(RecentPaths::Exports) + QStringLiteral("/answers.jsonl"), tr("JSON lines (*.jsonl);;Table (*.csv)"));
    if (path.isEmpty())
        return;
    const IoReport report = ScreenExport::saveAnswers(*m_host.project, *screen, path);
    if (report.ok) {
        RecentPaths::remember(RecentPaths::Exports, QFileInfo(path).absolutePath());
        QMessageBox::information(this, windowTitle(), tr("%n answer(s) saved.", nullptr, report.frames));
    } else {
        QMessageBox::warning(this, windowTitle(), report.error);
    }
}

// ---- which second image belongs to which --------------------------------------------------------

QWidget *ScreensDialog::pairsPage()
{
    auto *page = new QWidget(this);
    auto *intro = new QLabel(tr("For screens with a second image, such as infrared beside visible, or before beside after. Both are in this project, or the second ones in another folder."), page);
    intro->setWordWrap(true);
    const PairRule &rule = std::as_const(*m_host.project).screens().pairs;
    m_folder = new QLineEdit(QDir::toNativeSeparators(rule.folder), page);
    m_folder->setObjectName(QStringLiteral("pairFolder"));
    m_folder->setPlaceholderText(tr("empty: they are in this project"));
    auto *choose = new QPushButton(tr("Choose..."), page);
    m_byName = new QRadioButton(tr("By their names"), page);
    m_byTable = new QRadioButton(tr("By a table with two columns (CSV)"), page);
    (rule.from == PairRule::From::Table ? m_byTable : m_byName)->setChecked(true);
    m_replace = new QLineEdit(rule.replace, page);
    m_replace->setObjectName(QStringLiteral("pairReplace"));
    m_replace->setPlaceholderText(tr("_visible"));
    m_with = new QLineEdit(rule.with, page);
    m_with->setObjectName(QStringLiteral("pairWith"));
    m_with->setPlaceholderText(tr("_infrared"));
    m_tableFile = new QLineEdit(QDir::toNativeSeparators(rule.table), page);
    auto *chooseTable = new QPushButton(tr("Choose..."), page);
    m_pairState = new QLabel(page);
    m_pairState->setObjectName(QStringLiteral("pairState"));
    m_pairState->setWordWrap(true);
    m_noCorrection = new QPushButton(tr("Forget the Matched Points"), page);
    auto *others = new QPushButton(tr("Labels for the Second Images..."), page);
    others->setToolTip(tr("A project of its own for the other folder, with all labels moved to the matching places"));

    auto *folderRow = new QHBoxLayout;
    folderRow->addWidget(m_folder, 1);
    folderRow->addWidget(choose);
    auto *names = new QHBoxLayout;
    names->addWidget(m_replace);
    names->addWidget(new QLabel(tr("becomes"), page));
    names->addWidget(m_with);
    auto *tableRow = new QHBoxLayout;
    tableRow->addWidget(m_tableFile, 1);
    tableRow->addWidget(chooseTable);
    auto *form = new QFormLayout;
    form->addRow(tr("Folder of the second images:"), folderRow);
    form->addRow(m_byName);
    form->addRow(tr("In the name:"), names);
    form->addRow(m_byTable);
    form->addRow(tr("Table:"), tableRow);
    auto *actions = new QHBoxLayout;
    actions->addWidget(others);
    actions->addWidget(m_noCorrection);
    actions->addStretch();
    auto *layout = new QVBoxLayout(page);
    layout->addWidget(intro);
    layout->addLayout(form);
    layout->addWidget(m_pairState);
    layout->addLayout(actions);
    layout->addStretch();
    connect(choose, &QPushButton::clicked, this, [this] {
        const QString path = FileChooser::getExistingDirectory(this, tr("Folder of the Second Images"), RecentPaths::dir(RecentPaths::Datasets));
        if (!path.isEmpty()) {
            m_folder->setText(QDir::toNativeSeparators(path));
            takePairs();
        }
    });
    connect(chooseTable, &QPushButton::clicked, this, [this] {
        const QString path = FileChooser::getOpenFileName(this, tr("Table of Pairs"), RecentPaths::dir(RecentPaths::Datasets), tr("Tables (*.csv *.tsv *.txt)"));
        if (!path.isEmpty()) {
            m_tableFile->setText(QDir::toNativeSeparators(path));
            m_byTable->setChecked(true);
            takePairs();
        }
    });
    for (QLineEdit *line : {m_folder, m_replace, m_with, m_tableFile})
        connect(line, &QLineEdit::editingFinished, this, &ScreensDialog::takePairs);
    connect(m_byTable, &QRadioButton::toggled, this, &ScreensDialog::takePairs);
    connect(m_noCorrection, &QPushButton::clicked, this, [this] {
        m_host.project->screens().pairs.correction.clear();
        changed();
        countPairs();
    });
    connect(others, &QPushButton::clicked, this, &ScreensDialog::labelsForOthers);
    countPairs();
    return page;
}

void ScreensDialog::takePairs()
{
    PairRule rule = std::as_const(*m_host.project).screens().pairs;
    rule.folder = m_folder->text().trimmed().isEmpty() ? QString() : QDir::cleanPath(QDir::fromNativeSeparators(m_folder->text().trimmed()));
    rule.replace = m_replace->text().trimmed();
    rule.with = m_with->text().trimmed();
    rule.table = m_tableFile->text().trimmed().isEmpty() ? QString() : QDir::cleanPath(QDir::fromNativeSeparators(m_tableFile->text().trimmed()));
    rule.from = m_byTable->isChecked() ? PairRule::From::Table : PairRule::From::Name;
    if (!(rule == std::as_const(*m_host.project).screens().pairs)) {
        m_host.project->screens().pairs = rule;
        changed();
    }
    countPairs();
}

void ScreensDialog::countPairs()
{
    const PairRule &rule = std::as_const(*m_host.project).screens().pairs;
    m_replace->setEnabled(!m_byTable->isChecked());
    m_with->setEnabled(!m_byTable->isChecked());
    m_tableFile->setEnabled(m_byTable->isChecked());
    m_noCorrection->setEnabled(!rule.correction.isEmpty());
    if (rule == PairRule()) {
        m_pairState->clear();
        return;
    }
    const ImagePairs pairs(*m_host.project, rule);
    const int count = pairs.count(), all = std::as_const(*m_host.project).frameCount();
    m_pairState->setText(!pairs.problem().isEmpty() ? pairs.problem()
                         : count == 0 ? tr("None of the %1 images has a second one like this.").arg(all)
                                      : tr("%1 of %2 images have a second one.").arg(count).arg(all) + (rule.correction.isEmpty() ? QString() : QLatin1Char(' ') + tr("Labels are moved by the points that you matched.")));
    if (const int unclear = pairs.unclear(); unclear > 0)
        m_pairState->setText(m_pairState->text() + QLatin1Char(' ') + tr("%n image(s) have none, as several fit equally well by their name and folder.", nullptr, unclear));
}

void ScreensDialog::labelsForOthers()
{
    takePairs();
    const PairRule rule = std::as_const(*m_host.project).screens().pairs;
    const QString path = FileChooser::getSaveFileName(this, tr("Project for the Second Images"), RecentPaths::dir(RecentPaths::Projects) + QStringLiteral("/second-images.json"), tr("Project (*.json)"));
    if (path.isEmpty())
        return;
    QString error;
    int images = 0;
    const int unclear = ImagePairs(*m_host.project, rule).unclear();
    bool ok = false;
    const std::shared_ptr<void> still = m_host.holdStill();
    ProgressRunner::run(this, windowTitle(), tr("Image %1 of %2"), [&](const ProgressRunner::Progress &progress) { ok = ImagePairs::saveOther(*m_host.project, rule, path, &images, &error, progress); });
    if (ok)
        m_pairState->setText(tr("%n image(s) have their labels in %1. Open it to look them through.", nullptr, images).arg(QDir::toNativeSeparators(path))
                             + (unclear > 0 ? QLatin1Char(' ') + tr("%n image(s) have none, as several fit equally well by their name and folder.", nullptr, unclear) : QString()));
    else if (!error.isEmpty())
        QMessageBox::warning(this, windowTitle(), error);
}

// ---- questions with several answers --------------------------------------------------------------

QWidget *ScreensDialog::comparisonsPage()
{
    auto *page = new QWidget(this);
    auto *intro = new QLabel(tr("Two or more answers to the same question, for you to choose the better one. Models learn from this what you prefer. Names of models are not shown while you choose."), page);
    intro->setWordWrap(true);
    m_compared = new QLabel(page);
    m_compared->setObjectName(QStringLiteral("comparedState"));
    m_compared->setWordWrap(true);
    auto *read = new QPushButton(tr("From a File..."), page), *ask = new QPushButton(tr("Ask Two Models..."), page);
    read->setToolTip(tr("JSON, JSON lines or CSV with the image, the question and its answers"));
    m_save = new QPushButton(tr("Save for Training..."), page);
    m_save->setToolTip(tr("As chosen and rejected answers, for TRL's DPO trainer"));
    m_deleteAll = new QPushButton(tr("Delete All"), page);
    auto *row = new QHBoxLayout;
    for (QPushButton *button : {read, ask, m_save, m_deleteAll})
        row->addWidget(button);
    row->addStretch();
    auto *layout = new QVBoxLayout(page);
    layout->addWidget(intro);
    layout->addWidget(m_compared);
    layout->addLayout(row);
    layout->addStretch();
    connect(read, &QPushButton::clicked, this, &ScreensDialog::readComparisons);
    connect(ask, &QPushButton::clicked, this, &ScreensDialog::askModels);
    connect(m_save, &QPushButton::clicked, this, &ScreensDialog::saveForTraining);
    connect(m_deleteAll, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, windowTitle(), tr("Delete all questions with their answers and what was decided? This cannot be undone.")) != QMessageBox::Yes)
            return;
        m_host.project->screens().comparisons.clear();
        changed();
        refresh();
    });
    return page;
}

void ScreensDialog::readComparisons()
{
    const QString path = FileChooser::getOpenFileName(this, tr("Questions with Answers"), RecentPaths::dir(RecentPaths::Datasets), tr("Questions (*.json *.jsonl *.csv *.tsv)"));
    if (path.isEmpty())
        return;
    int missing = 0;
    QString error;
    const QVector<Comparison> found = ScreenExport::readComparisons(*m_host.project, path, &missing, &error);
    if (found.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), error);
        return;
    }
    RecentPaths::remember(RecentPaths::Datasets, QFileInfo(path).absolutePath());
    m_host.project->screens().comparisons += found;
    changed();
    refresh();
    if (missing > 0)
        m_compared->setText(m_compared->text() + QLatin1Char(' ') + tr("%1 were left out: their images are not in this project.").arg(missing));
}

void ScreensDialog::askModels()
{
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Ask Two Models"));
    dialog.setObjectName(QStringLiteral("askTwoDialog"));
    auto *first = new ServerChooser(&dialog), *second = new ServerChooser(&dialog);
    first->setSettings(ChatServer::Settings::saved());
    second->setSettings(ChatServer::Settings::saved());
    auto *prompts = new QPlainTextEdit(&dialog);
    prompts->setObjectName(QStringLiteral("askPrompts"));
    prompts->setPlaceholderText(tr("One question on each line:\nDescribe this image in one sentence.\nWhat could be dangerous here?"));
    auto *where = new QComboBox(&dialog);
    where->addItem(tr("this image"), 1);
    where->addItem(tr("20 images from all over"), 20);
    where->addItem(tr("100 images from all over"), 100);
    where->addItem(tr("all images"), 0);
    where->setCurrentIndex(1);
    auto *state = new QLabel(&dialog);
    state->setWordWrap(true);
    auto *bar = new QProgressBar(&dialog);
    bar->hide();
    auto *form = new QFormLayout;
    form->addRow(tr("One model:"), first);
    form->addRow(tr("The other:"), second);
    form->addRow(tr("Ask:"), prompts);
    form->addRow(tr("About:"), where);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto *run = buttons->addButton(tr("Ask"), QDialogButtonBox::ActionRole);
    run->setObjectName(QStringLiteral("askRun"));
    auto *layout = new QVBoxLayout(&dialog);
    layout->addLayout(form);
    layout->addWidget(state);
    layout->addWidget(bar);
    layout->addWidget(buttons);
    dialog.resize(640, 380);
    AnswerRun answers(m_host.project);
    const auto frames = [this, where] {
        const Project &project = *m_host.project;
        QList<int> all;
        if (where->currentData().toInt() == 1)
            return QList<int>{project.currentIndex()};
        for (int frame = 0; frame < project.frameCount(); ++frame) {
            if (!project.annotationsAt(frame).isLeftOut())
                all << frame;
        }
        const int wanted = where->currentData().toInt();
        if (wanted == 0 || all.size() <= wanted)
            return all;
        QList<int> some;
        for (int i = 0; i < wanted; ++i)
            some << all.at(int(qint64(i) * all.size() / wanted));
        return some;
    };
    connect(run, &QPushButton::clicked, &dialog, [&] {
        if (answers.isRunning()) {
            answers.stop();
            return;
        }
        AnswerRun::Setup setup;
        setup.models = {first->settings(), second->settings()};
        for (const QString &line : prompts->toPlainText().split(QLatin1Char('\n'))) {
            if (!line.simplified().isEmpty())
                setup.prompts << line.simplified();
        }
        const int each = int(frames().size() * setup.prompts.size());
        if (!ServerChooser::confirm(&dialog, {{setup.models.at(0), first->model(), each}, {setup.models.at(1), second->model(), each}}))
            return;
        QString error;
        if (!answers.start(frames(), setup, &error)) {
            state->setText(error);
            return;
        }
        bar->setMaximum(answers.total());
        bar->show();
        run->setText(tr("Stop"));
    });
    connect(&answers, &AnswerRun::progress, bar, &QProgressBar::setValue);
    connect(&answers, &AnswerRun::finished, &dialog, [&] {
        bar->hide();
        run->setText(tr("Ask"));
        const int count = int(answers.comparisons().size());
        if (count > 0) {
            m_host.project->screens().comparisons += answers.comparisons();
            changed();
            refresh();
        }
        const QString added = tr("%n question(s) with two answers were added.", nullptr, count);
        state->setText(answers.error().isEmpty() ? added : count > 0 ? answers.error() + QLatin1Char(' ') + added : answers.error());
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.exec();
    answers.stop();
}

void ScreensDialog::saveForTraining()
{
    const QString chosenFolder = FileChooser::getExistingDirectory(this, tr("Folder for the Training Data"), RecentPaths::dir(RecentPaths::Exports));
    if (chosenFolder.isEmpty())
        return;
    ScreenExport::TrlOptions options;
    options.folder = QDir(chosenFolder).isEmpty() ? chosenFolder : chosenFolder + QStringLiteral("/better-answers");
    const std::shared_ptr<void> still = m_host.holdStill();
    IoReport report;
    ProgressRunner::run(this, windowTitle(), tr("Question %1 of %2"), [&](const ProgressRunner::Progress &progress) {
        options.progress = progress;
        report = ScreenExport::saveForTrl(*m_host.project, options);
    });
    if (!report.ok) {
        QMessageBox::warning(this, windowTitle(), report.error);
        return;
    }
    RecentPaths::remember(RecentPaths::Exports, options.folder);
    QMessageBox::information(this, windowTitle(), tr("%1 pairs of answers are in %2.").arg(report.shapes).arg(QDir::toNativeSeparators(options.folder)) + QStringLiteral("\n\n") + report.notes.join(QLatin1Char('\n')));
}
