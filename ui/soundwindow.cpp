#include "soundwindow.h"

#include "classeditdialog.h"
#include "recentpaths.h"
#include "soundview.h"

#include "../io/soundexport.h"
#include "progressrunner.h"
#include "placechooser.h"
#include "filechooser.h"
#include "../core/fileio.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QTableWidget>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUndoCommand>
#include <QUndoStack>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

#ifdef PICANNOTATE_WITH_MULTIMEDIA
#include <QAudioOutput>
#include <QMediaPlayer>
#endif

#include <algorithm>
#include <functional>

namespace {

class FileChange : public QUndoCommand
{
public:
    FileChange(const std::function<void(int, const SoundFile &)> &set, int index, const SoundFile &before, const SoundFile &after, const QString &text)
        : QUndoCommand(text)
        , m_set(set)
        , m_index(index)
        , m_before(before)
        , m_after(after)
    {
    }
    void undo() override { m_set(m_index, m_before); }
    void redo() override { m_set(m_index, m_after); }

private:
    std::function<void(int, const SoundFile &)> m_set;
    int m_index;
    SoundFile m_before;
    SoundFile m_after;
};

class ClassChange : public QUndoCommand
{
public:
    ClassChange(const std::function<void(const LabelClass &, const LabelClass &)> &step, const LabelClass &before, const LabelClass &after, const QString &text)
        : QUndoCommand(text)
        , m_step(step)
        , m_before(before)
        , m_after(after)
    {
    }
    void undo() override { m_step(m_after, m_before); }
    void redo() override { m_step(m_before, m_after); }

private:
    std::function<void(const LabelClass &, const LabelClass &)> m_step;
    LabelClass m_before;
    LabelClass m_after;
};

} // namespace

SoundWindow::SoundWindow(QWidget *parent)
    : QMainWindow(parent, Qt::Window)
    , m_undo(new QUndoStack(this))
    , m_loader(new SoundLoader(this))
    , m_view(new SoundView(this))
    , m_files(new QListWidget(this))
    , m_marks(new QTableWidget(0, 5, this))
    , m_editor(new QWidget(this))
    , m_form(new QFormLayout(m_editor))
    , m_class(new QComboBox(this))
    , m_speaker(new QComboBox(this))
    , m_text(new QPlainTextEdit(this))
    , m_checked(new QCheckBox(tr("I have checked this text"), this))
    , m_recordingClasses(new QListWidget(this))
    , m_done(new QCheckBox(tr("This recording is done"), this))
    , m_state(new QLabel(this))
    , m_playing(new QTimer(this))
    , m_transcriber(new Transcriber(this))
    , m_writeLoader(new SoundLoader(this))
{
    setObjectName(QStringLiteral("soundWindow"));
    setWindowTitle(tr("Recordings[*]"));
    m_files->setObjectName(QStringLiteral("soundFiles"));
    m_marks->setObjectName(QStringLiteral("soundMarks"));
    m_text->setObjectName(QStringLiteral("soundText"));
    m_marks->setHorizontalHeaderLabels({tr("From"), tr("To"), tr("Class"), tr("Speaker"), tr("Text")});
    m_marks->verticalHeader()->hide();
    m_marks->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_marks->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Stretch);
    m_marks->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_marks->setSelectionMode(QAbstractItemView::SingleSelection);
    m_marks->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_speaker->setEditable(true);
    m_speaker->setInsertPolicy(QComboBox::NoInsert);
    m_text->setMaximumHeight(110);
    m_text->setPlaceholderText(tr("What is said. F9: speak instead of typing."));
    m_form->addRow(tr("Class:"), m_class);
    m_form->addRow(tr("Speaker:"), m_speaker);
    m_form->addRow(tr("Text:"), m_text);
    m_form->addRow(QString(), m_checked);

    auto *below = new QSplitter(this);
    below->addWidget(m_marks);
    below->addWidget(m_editor);
    below->setStretchFactor(0, 3);
    below->setStretchFactor(1, 2);
    auto *middle = new QSplitter(Qt::Vertical, this);
    middle->addWidget(m_view);
    middle->addWidget(below);
    middle->setStretchFactor(0, 3);
    middle->setStretchFactor(1, 2);
    setCentralWidget(middle);

    auto *left = new QDockWidget(tr("Recordings"), this);
    left->setObjectName(QStringLiteral("soundFilesDock"));
    left->setWidget(m_files);
    addDockWidget(Qt::LeftDockWidgetArea, left);
    auto *whole = new QWidget(this);
    auto *wholeLayout = new QVBoxLayout(whole);
    auto *addWhole = new QPushButton(tr("Add a Class..."), whole);
    addWhole->setObjectName(QStringLiteral("soundAddWhole"));
    wholeLayout->addWidget(m_recordingClasses, 1);
    wholeLayout->addWidget(addWhole);
    wholeLayout->addWidget(m_done);
    auto *wholeDock = new QDockWidget(tr("The Whole Recording"), this);
    wholeDock->setObjectName(QStringLiteral("soundWholeDock"));
    wholeDock->setWidget(whole);
    addDockWidget(Qt::LeftDockWidgetArea, wholeDock);
    statusBar()->addWidget(m_state, 1);
    setupActions();
    resize(1200, 760);

    connect(m_loader, &SoundLoader::loaded, this, [this](const SoundSamples &samples, const QString &error) {
        m_samples = samples;
        m_view->setSamples(samples);
        if (!error.isEmpty()) {
            say(error);
            return;
        }
        if (m_at >= 0 && m_project.file(m_at).seconds != samples.seconds()) {
            SoundFile file = m_project.file(m_at);
            file.seconds = samples.seconds();
            m_project.setFile(m_at, file);
        }
        say(tr("%1 long").arg(SoundExport::clock(samples.seconds())));
    });
    connect(m_loader, &SoundLoader::progress, this, [this](double share) { say(tr("Reading the recording: %1 %").arg(int(share * 100))); });
    connect(m_files, &QListWidget::currentRowChanged, this, [this](int row) {
        if (!m_filling && row >= 0)
            goTo(row);
    });
    connect(m_view, &SoundView::selectionChanged, this, &SoundWindow::selectMark);
    connect(m_view, &SoundView::markDrawn, this, &SoundWindow::addMark);
    connect(m_view, &SoundView::markActivated, this, [this](const QString &id) {
        selectMark(id);
        if (const SoundMark *one = mark())
            play(one->from, one->to);
    });
    connect(m_view, &SoundView::markMoved, this, [this](const QString &id, double from, double to, int lane) {
        takeMark();        // as before every change: showing the marks anew would throw away what is being typed
        SoundFile file = m_project.file(m_at);
        const int index = file.indexOf(id);
        if (index < 0)
            return;
        file.marks[index].from = from;
        file.marks[index].to = to;
        file.marks[index].lane = lane;
        file.sort();
        change(file, tr("Move a mark"));
    });
    connect(m_view, &SoundView::playheadMoved, this, [this](double seconds) {
#ifdef PICANNOTATE_WITH_MULTIMEDIA
        if (m_player && m_player->isPlaying())
            m_player->setPosition(qint64(seconds * 1000));
#else
        Q_UNUSED(seconds);
#endif
    });
    connect(m_marks, &QTableWidget::itemSelectionChanged, this, [this] {
        if (m_filling || m_marks->currentRow() < 0 || !m_marks->item(m_marks->currentRow(), 0))
            return;
        selectMark(m_marks->item(m_marks->currentRow(), 0)->data(Qt::UserRole).toString());
    });
    connect(m_class, &QComboBox::activated, this, [this] {
        takeMark();
        showMark();        // another class has other fields
    });
    connect(m_speaker, &QComboBox::activated, this, &SoundWindow::takeMark);
    connect(m_speaker->lineEdit(), &QLineEdit::editingFinished, this, &SoundWindow::takeMark);
    connect(m_checked, &QCheckBox::clicked, this, &SoundWindow::takeMark);
    // A text is one step when the field is left, not one for every letter.
    auto *typed = new QTimer(this);
    typed->setSingleShot(true);
    typed->setInterval(700);
    connect(m_text, &QPlainTextEdit::textChanged, this, [this, typed] {
        if (!m_filling)
            typed->start();
    });
    connect(typed, &QTimer::timeout, this, &SoundWindow::takeMark);
    connect(m_recordingClasses, &QListWidget::itemChanged, this, [this] {
        if (m_filling || m_at < 0)
            return;
        QStringList ticked;
        for (int i = 0; i < m_recordingClasses->count(); ++i) {
            if (m_recordingClasses->item(i)->checkState() == Qt::Checked)
                ticked << m_recordingClasses->item(i)->text();
        }
        takeMark();
        SoundFile file = m_project.file(m_at);
        file.classes = ticked;
        change(file, tr("Classes of the recording"));
    });
    connect(addWhole, &QPushButton::clicked, this, [this] {
        const QString name = QInputDialog::getText(this, tr("Add a Class"), tr("A class for whole recordings, such as \"traffic\":")).simplified();
        if (name.isEmpty() || m_project.fileClasses().contains(name))
            return;
        m_project.setFileClasses(m_project.fileClasses() + QStringList{name});
        m_classesChanged = true;
        refresh();
    });
    connect(m_done, &QCheckBox::clicked, this, [this](bool on) {
        if (m_at < 0)
            return;
        takeMark();
        SoundFile file = m_project.file(m_at);
        file.done = on;
        change(file, on ? tr("Done") : tr("Not done"));
    });
    connect(m_undo, &QUndoStack::cleanChanged, this, [this] { setWindowModified(unsaved()); });
    connect(m_transcriber, &Transcriber::written, this, &SoundWindow::takeWritten);
    connect(m_transcriber, &Transcriber::progress, this, [this](int done, int total) {
        if (m_writing >= 0)
            say(tr("Writing down %1%2").arg(m_project.file(m_writing).name, total > 1 ? tr(": %1 of %2").arg(done + 1).arg(total) : QStringLiteral("...")));
    });
    connect(m_transcriber, &Transcriber::partWritten, this, [this](const QString &text, const QString &language, const QString &error) {
        if (!error.isEmpty() || text.isEmpty()) {
            say(error.isEmpty() ? tr("Nothing was understood.") : error);
            return;
        }
        takeMark();
        // For the mark that it was asked for: another one may be selected by now, or this one gone.
        SoundFile file = m_partAt < 0 ? SoundFile() : m_project.file(m_partAt);
        const int index = file.indexOf(m_partMark);
        if (index < 0)
            return;
        file.marks[index].text = text;
        file.marks[index].language = language;
        file.marks[index].origin = TextOrigin::fromModel(SpeechServer::Settings::saved().model);
        changeAt(m_partAt, file, tr("Write down a mark"));
        say(tr("Written down. Check it."));
    });
    connect(m_writeLoader, &SoundLoader::loaded, this, [this](const SoundSamples &samples, const QString &error) {
        if (!error.isEmpty()) {
            say(error);
            writeNextFile();
            return;
        }
        m_transcriber->write(samples, SpeechServer::Settings::saved());
    });
    m_playing->setInterval(30);
    connect(m_playing, &QTimer::timeout, this, [this] {
#ifdef PICANNOTATE_WITH_MULTIMEDIA
        const double now = m_player->position() / 1000.0;
        m_view->setPlayhead(now, true);
        if (m_playTo >= 0.0 && now >= m_playTo)
            stopPlaying();
#endif
    });
#ifdef PICANNOTATE_WITH_MULTIMEDIA
    m_player = new QMediaPlayer(this);
    m_output = new QAudioOutput(this);
    m_player->setAudioOutput(m_output);
    connect(m_player, &QMediaPlayer::playbackStateChanged, this, [this](QMediaPlayer::PlaybackState state) {
        const bool on = state == QMediaPlayer::PlayingState;
        m_play->setText(on ? tr("Pause") : tr("Play"));
        if (on)
            m_playing->start();
        else
            m_playing->stop();
    });
    connect(m_player, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error, const QString &text) { say(text); });
#endif
    m_editor->setEnabled(false);
    refresh();
}

SoundWindow::~SoundWindow()
{
    m_undo->disconnect(this);
#ifdef PICANNOTATE_WITH_MULTIMEDIA
    m_player->disconnect(this);
    m_player->stop();
#endif
}

void SoundWindow::say(const QString &text)
{
    m_state->setText(text);
}

void SoundWindow::setupActions()
{
    auto *bar = addToolBar(tr("Recordings"));
    bar->setObjectName(QStringLiteral("soundBar"));
    bar->setMovable(false);
    const auto action = [this, bar](const QString &text, const char *name, const QKeySequence &keys, const QString &tip, auto handler) {
        auto *one = new QAction(text, this);
        one->setObjectName(QString::fromLatin1(name));
        one->setShortcut(keys);
        one->setToolTip(keys.isEmpty() ? tip : QStringLiteral("%1 (%2)").arg(tip, keys.toString(QKeySequence::NativeText)));
        connect(one, &QAction::triggered, this, handler);
        addAction(one);
        bar->addAction(one);
        return one;
    };
    action(tr("Open Folder..."), "soundOpenFolder", {}, tr("All recordings of a folder: WAV, MP3, FLAC, OGG and others, and videos"), [this] {
        const QString path = FileChooser::getExistingDirectory(this, tr("Folder with Recordings"), RecentPaths::dir(RecentPaths::Datasets));
        if (!path.isEmpty() && mayClose())
            openFolder(path);
    });
    action(tr("Open Project..."), "soundOpenProject", QKeySequence::Open, tr("A project of recordings that was saved before"), [this] {
        const QString path = FileChooser::getOpenFileName(this, tr("Open a Project of Recordings"), RecentPaths::dir(RecentPaths::Projects), tr("Projects (*.json)"));
        if (!path.isEmpty() && mayClose())
            openProject(path);
    });
    action(tr("Save"), "soundSave", QKeySequence::Save, tr("Save the project"), [this] { save(); });
    bar->addSeparator();
    QAction *undo = m_undo->createUndoAction(this), *redo = m_undo->createRedoAction(this);
    undo->setShortcut(QKeySequence::Undo);
    redo->setShortcut(QKeySequence::Redo);
    bar->addAction(undo);
    bar->addAction(redo);
    bar->addSeparator();
    m_play = action(tr("Play"), "soundPlay", QKeySequence(Qt::CTRL | Qt::Key_Space), tr("Play from the red line, or pause"), [this] {
#ifdef PICANNOTATE_WITH_MULTIMEDIA
        if (m_player->isPlaying())
            stopPlaying();
        else
            play(m_view->playhead() >= m_view->seconds() - 0.05 ? 0.0 : m_view->playhead(), -1.0);
#endif
    });
    action(tr("Play Mark"), "soundPlayMark", QKeySequence(Qt::CTRL | Qt::Key_P), tr("Play what is selected, again and again if you like"), [this] {
        if (const SoundMark *one = mark())
            play(one->from, one->to);
    });
#ifndef PICANNOTATE_WITH_MULTIMEDIA
    for (QAction *one : actions()) {
        if (one->objectName().startsWith(QLatin1String("soundPlay"))) {
            one->setEnabled(false);
            one->setToolTip(tr("This build cannot play: it was made without Qt Multimedia"));
        }
    }
#endif
    action(tr("Next"), "soundNextMark", QKeySequence(Qt::CTRL | Qt::Key_Down), tr("The next mark, and play it"), [this] { stepMark(1); });
    action(tr("Previous"), "soundPreviousMark", QKeySequence(Qt::CTRL | Qt::Key_Up), tr("The mark before, and play it"), [this] { stepMark(-1); });
    action(tr("Cut Here"), "soundSplit", QKeySequence(Qt::CTRL | Qt::Key_X), tr("Two marks of the selected one, at the red line"), [this] { split(); });
    action(tr("Delete"), "soundDelete", QKeySequence::Delete, tr("Delete the selected mark"), [this] { removeMark(); });
    bar->addSeparator();
    action(tr("Find Loud Parts"), "soundLoud", {}, tr("A mark for every stretch that is not silent, on the first lane"), [this] { cutLoudParts(); });
    m_write = action(tr("Write Down"), "soundWrite", {}, tr("A speech model on your own computer writes down what is said, and who says it. Drafts, for you to check"), [this] { writeAll(false); });
    auto *more = new QMenu(this);
    more->addAction(tr("This Recording"), this, [this] { writeAll(false); });
    more->addAction(tr("The Selected Mark"), this, [this] {
        const SoundMark *one = mark();
        if (!one)
            say(tr("Select a mark first."));
        else if (!SpeechServer::Settings::saved().isReady())
            editServer(this);
        else {
            m_partAt = m_at;
            m_partMark = one->id;
            m_transcriber->writePart(m_samples, one->from, one->to, SpeechServer::Settings::saved());
        }
    });
    more->addAction(tr("All Recordings Without Marks"), this, [this] { writeAll(true); });
    more->addSeparator();
    more->addAction(tr("Speech Server..."), this, [this] { editServer(this); });
    m_write->setMenu(more);
    if (auto *button = qobject_cast<QToolButton *>(bar->widgetForAction(m_write)))
        button->setPopupMode(QToolButton::MenuButtonPopup);
    bar->addSeparator();
    action(tr("Classes..."), "soundClasses", {}, tr("Classes of marks, their colours and fields, and the lanes"), [this] { editClasses(); });
    action(tr("Export..."), "soundExport", {}, tr("CVAT, Audacity, subtitles, who speaks when, training speech recognition"), [this] { exportLabels(); });
    action(tr("Import..."), "soundImport", {}, tr("Labels from CVAT's table, Audacity, subtitles or RTTM"), [this] { importLabels(); });
}

// ---- opening and saving -------------------------------------------------------------------------

bool SoundWindow::unsaved() const
{
    return !m_undo->isClean() || m_classesChanged;
}

bool SoundWindow::mayClose()
{
    takeMark();
    if (!unsaved())
        return true;
    const auto answer = QMessageBox::question(this, tr("Recordings"), tr("Save the labels of the recordings?"), QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    return answer == QMessageBox::Discard || (answer == QMessageBox::Save && save());
}

void SoundWindow::opened(const SoundProject &project, const QString &file)
{
    stopPlaying();
    dropWriting();         // before the old recordings are gone: it is about them
    m_project = project;
    m_file = file;
    m_undo->clear();
    m_classesChanged = false;
    m_at = -1;
    fillFiles();
    setWindowTitle(tr("%1[*]: Recordings").arg(m_file.isEmpty() ? QDir(m_project.folder()).dirName() : QFileInfo(m_file).completeBaseName()));
    setWindowModified(false);
    goTo(0);
}

void SoundWindow::take(const SoundProject &project, const QString &file)
{
    opened(project, file);
}

bool SoundWindow::openFolder(const QString &folder)
{
    SoundProject project;
    QString error;
    if (!project.openFolder(folder, &error)) {
        QMessageBox::warning(this, tr("Recordings"), error);
        return false;
    }
    RecentPaths::remember(RecentPaths::Datasets, folder);
    opened(project, QString());
    return true;
}

bool SoundWindow::openFile(const QString &file)
{
    SoundProject project;
    QString error;
    if (!project.openFile(file, &error)) {
        QMessageBox::warning(this, tr("Recordings"), error);
        return false;
    }
    opened(project, QString());
    return true;
}

bool SoundWindow::openProject(const QString &file)
{
    SoundProject project;
    QString error;
    if (!project.load(file, &error)) {
        QMessageBox::warning(this, tr("Recordings"), error);
        return false;
    }
    RecentPaths::remember(RecentPaths::Projects, QFileInfo(file).absolutePath());
    opened(project, file);
    return true;
}

bool SoundWindow::save(const QString &file)
{
    takeMark();
    QString path = file.isEmpty() ? m_file : file;
    if (path.isEmpty()) {
        path = FileChooser::getSaveFileName(this, tr("Save the Project of Recordings"), RecentPaths::dir(RecentPaths::Projects) + QStringLiteral("/recordings.json"), tr("Projects (*.json)"));
        if (path.isEmpty())
            return false;
    }
    QString error;
    if (!m_project.save(path, &error)) {
        QMessageBox::warning(this, tr("Recordings"), error);
        return false;
    }
    m_file = path;
    RecentPaths::remember(RecentPaths::Projects, QFileInfo(path).absolutePath());
    m_undo->setClean();
    m_classesChanged = false;
    setWindowTitle(tr("%1[*]: Recordings").arg(QFileInfo(m_file).completeBaseName()));
    setWindowModified(false);
    say(tr("Saved."));
    return true;
}

void SoundWindow::closeEvent(QCloseEvent *event)
{
    if (!mayClose()) {
        event->ignore();
        return;
    }
    stopPlaying();
    dropWriting();
    emit closed();
    QMainWindow::closeEvent(event);
}

// ---- what is shown ---------------------------------------------------------------------------------

void SoundWindow::fillFiles()
{
    m_filling = true;
    m_files->clear();
    for (int i = 0; i < m_project.count(); ++i) {
        const SoundFile &file = m_project.file(i);
        auto *item = new QListWidgetItem((file.done ? QStringLiteral("\u2713 ") : file.isLabelled() ? QStringLiteral("\u2022 ") : QStringLiteral("   ")) + file.name, m_files);
        item->setToolTip(QDir::toNativeSeparators(m_project.pathOf(i)));
    }
    m_files->setCurrentRow(m_at);
    m_filling = false;
}

void SoundWindow::goTo(int index)
{
    if (index < 0 || index >= m_project.count() || index == m_at)
        return;
    takeMark();
    stopPlaying();
    m_at = index;
    m_view->setSelected(QString());
    m_samples = SoundSamples();
    m_view->setSamples(m_samples);
    say(tr("Reading the recording..."));
    m_loader->load(m_project.pathOf(index));
#ifdef PICANNOTATE_WITH_MULTIMEDIA
    m_player->setSource(QUrl::fromLocalFile(FileIO::localPath(m_project.pathOf(index))));
#endif
    refresh();
}

const SoundMark *SoundWindow::mark() const
{
    if (m_at < 0)
        return nullptr;
    const int index = m_project.file(m_at).indexOf(m_view->selected());
    return index < 0 ? nullptr : &m_project.file(m_at).marks.at(index);
}

void SoundWindow::refresh()
{
    const SoundFile file = m_at < 0 ? SoundFile() : m_project.file(m_at);
    m_view->setMarks(file.marks, &std::as_const(m_project).classes(), m_project.lanes());
    m_filling = true;
    m_marks->setRowCount(int(file.marks.size()));
    const auto time = [](double seconds) {
        const QString all = SoundExport::clock(seconds);
        return all.startsWith(QLatin1String("00:")) ? all.mid(3) : all;      // hours only where there are some
    };
    int row = -1;
    for (int i = 0; i < file.marks.size(); ++i) {
        const SoundMark &one = file.marks.at(i);
        const LabelClass *label = std::as_const(m_project).classes().findClass(one.labelId);
        const QStringList cells{time(one.from), time(one.to), label ? label->name : QString(), one.speaker, one.text};
        for (int c = 0; c < cells.size(); ++c) {
            auto *item = new QTableWidgetItem(cells.at(c));
            if (c == 0)
                item->setData(Qt::UserRole, one.id);
            if (c == 4 && one.origin.isDraft() && !one.text.isEmpty()) {
                QFont font = item->font();
                font.setItalic(true);
                item->setFont(font);
                item->setToolTip(tr("Written by %1, not checked yet").arg(one.origin.model));
            }
            m_marks->setItem(i, c, item);
        }
        if (one.id == m_view->selected())
            row = i;
    }
    if (row >= 0)
        m_marks->selectRow(row);
    else
        m_marks->clearSelection();
    m_recordingClasses->clear();
    for (const QString &name : m_project.fileClasses()) {
        auto *item = new QListWidgetItem(name, m_recordingClasses);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        item->setCheckState(file.classes.contains(name) ? Qt::Checked : Qt::Unchecked);
    }
    m_done->setChecked(file.done);
    m_done->setEnabled(m_at >= 0);
    m_filling = false;
    showMark();
    setWindowModified(unsaved());
}

void SoundWindow::selectMark(const QString &wanted)
{
    const QString id = wanted;      // it can lie in the marks that takeMark() replaces
    m_view->setSelected(id);
    takeMark();                     // what was typed belongs to the one before
    m_filling = true;
    for (int row = 0; row < m_marks->rowCount(); ++row) {
        if (m_marks->item(row, 0)->data(Qt::UserRole).toString() == id)
            m_marks->selectRow(row);
    }
    if (id.isEmpty())
        m_marks->clearSelection();
    m_filling = false;
    showMark();
}

void SoundWindow::showMark()
{
    const SoundMark *one = mark();
    m_filling = true;
    m_editor->setEnabled(one != nullptr);
    m_editor->setProperty("mark", one ? one->id : QString());
    m_class->clear();
    m_class->addItem(tr("no class"), -1);
    for (const LabelClass &label : std::as_const(m_project).classes().classes()) {
        QPixmap colour(12, 12);
        colour.fill(label.color);
        m_class->addItem(colour, label.name, label.id);
    }
    m_class->setCurrentIndex(std::max(0, m_class->findData(one ? one->labelId : -1)));
    // Somebody may be typing: a space at the end is where the next word begins, and stays.
    const QString speaker = one ? one->speaker : QString(), typed = m_speaker->currentText();
    m_speaker->clear();
    m_speaker->addItem(QString());
    m_speaker->addItems(m_project.speakers());
    m_speaker->setEditText(m_speaker->lineEdit()->hasFocus() && typed.simplified() == speaker.simplified() ? typed : speaker);
    if (m_text->toPlainText().trimmed() != (one ? one->text.trimmed() : QString()))
        m_text->setPlainText(one ? one->text : QString());
    m_checked->setChecked(one && !one->origin.isDraft());
    m_checked->setVisible(one && one->origin.writer == TextOrigin::Writer::Model);
    QVector<ClassField> fields;
    if (const LabelClass *label = one ? std::as_const(m_project).classes().findClass(one->labelId) : nullptr) {
        for (const ClassField &field : label->fields) {
            if (field.applies(one->fields))
                fields.append(field);
        }
    }
    if (fields != m_fields) {
        // Not deleted at once, as removeRow() does it: the editor whose value was just
        // changed is still telling so, and the change brings us here.
        for (QWidget *widget : std::as_const(m_fieldWidgets)) {
            const QFormLayout::TakeRowResult row = m_form->takeRow(widget);
            for (QLayoutItem *item : {row.labelItem, row.fieldItem}) {
                if (item && item->widget()) {
                    item->widget()->hide();
                    item->widget()->deleteLater();
                }
                delete item;
            }
        }
        m_fieldWidgets.clear();
        m_fields = fields;
        for (const ClassField &field : std::as_const(m_fields)) {
            QWidget *widget = nullptr;
            if (field.kind == ClassField::Kind::Choice || field.kind == ClassField::Kind::YesNo) {
                auto *box = new QComboBox(m_editor);
                box->addItem(QString());
                box->addItems(field.kind == ClassField::Kind::YesNo ? QStringList{tr("yes"), tr("no")} : field.choices);
                connect(box, &QComboBox::activated, this, [this] {
                    takeMark();
                    showMark();
                });
                widget = box;
            } else {
                auto *line = new QLineEdit(m_editor);
                connect(line, &QLineEdit::editingFinished, this, &SoundWindow::takeMark);
                widget = line;
            }
            widget->setProperty("field", field.name);
            m_form->addRow(field.name + QLatin1Char(':'), widget);
            m_fieldWidgets.append(widget);
        }
    }
    for (int i = 0; i < m_fields.size(); ++i) {
        const QVariant value = one->fields.value(m_fields.at(i).name);
        const bool yesNo = m_fields.at(i).kind == ClassField::Kind::YesNo;
        const QString text = !value.isValid() ? QString() : yesNo ? value.toBool() ? tr("yes") : tr("no") : value.toString();
        if (auto *box = qobject_cast<QComboBox *>(m_fieldWidgets.at(i)))
            box->setCurrentIndex(std::max(0, box->findText(text)));
        else if (auto *line = static_cast<QLineEdit *>(m_fieldWidgets.at(i)); line->text() != text && !(line->hasFocus() && m_fields.at(i).accepted(line->text()) == value))
            line->setText(text);        // but not over "1." on the way to 1.5
        auto *box = qobject_cast<QComboBox *>(m_fieldWidgets.at(i));
        m_fieldWidgets.at(i)->setProperty("shown", box ? box->currentText() : static_cast<QLineEdit *>(m_fieldWidgets.at(i))->text().trimmed());
    }
    m_filling = false;
}

void SoundWindow::takeMark()
{
    if (m_filling || m_at < 0 || !m_editor->isEnabled())
        return;
    SoundFile file = m_project.file(m_at);
    const int index = file.indexOf(m_editor->property("mark").toString());
    if (index < 0)
        return;
    SoundMark &one = file.marks[index];
    one.labelId = m_class->currentData().toInt();
    // Only what was changed here: looking at a mark that came from a file leaves it as it is.
    if (const QString speaker = m_speaker->currentText().simplified(); speaker != one.speaker.simplified())
        one.speaker = speaker;
    const QString text = m_text->toPlainText().trimmed();
    if (text != one.text.trimmed()) {
        one.text = text;
        one.origin.reviewed = true;      // who corrects it has read it
    } else if (one.origin.writer == TextOrigin::Writer::Model) {
        one.origin.reviewed = m_checked->isChecked();
    }
    if (const LabelClass *label = std::as_const(m_project).classes().findClass(one.labelId)) {
        QVariantMap fields;
        for (const ClassField &field : label->fields) {
            QVariant value = one.fields.value(field.name);
            for (int i = 0; i < m_fields.size(); ++i) {
                if (m_fields.at(i).name != field.name)
                    continue;
                const QWidget *widget = m_fieldWidgets.at(i);
                const auto *box = qobject_cast<const QComboBox *>(widget);
                const QString said = box ? box->currentText() : static_cast<const QLineEdit *>(widget)->text().trimmed();
                if (field == m_fields.at(i) && said == widget->property("shown").toString())
                    continue;
                value = said.isEmpty() ? QVariant() : field.kind == ClassField::Kind::YesNo ? QVariant(said == tr("yes")) : field.accepted(said);
            }
            if (value.isValid())
                fields.insert(field.name, value);
        }
        one.fields = fields;
    } else {
        one.fields.clear();
    }
    change(file, tr("Change a mark"));
}

// ---- changes -------------------------------------------------------------------------------------------

void SoundWindow::changeAt(int index, const SoundFile &after, const QString &what)
{
    if (index < 0 || m_project.file(index) == after)
        return;
    m_undo->push(new FileChange(
        [this](int at, const SoundFile &state) {
            SoundFile file = state;
            file.seconds = m_project.file(at).seconds;
            m_project.setFile(at, file);
            if (at == m_at) {
                refresh();
            } else {
                setWindowModified(unsaved());
            }
            if (QListWidgetItem *item = m_files->item(at))
                item->setText((file.done ? QStringLiteral("\u2713 ") : file.isLabelled() ? QStringLiteral("\u2022 ") : QStringLiteral("   ")) + file.name);
        },
        index, m_project.file(index), after, what));
}

void SoundWindow::changeClass(const LabelClass &wanted)
{
    const LabelClass *label = std::as_const(m_project).classes().findClass(wanted.id);
    if (!label || label->toJson() == wanted.toJson())
        return;
    m_undo->push(new ClassChange(
        [this](const LabelClass &from, const LabelClass &to) {
            m_project.classes().stepClass(from, to);
            refresh();
        },
        *label, wanted, tr("Change a class")));
}

void SoundWindow::change(const SoundFile &after, const QString &what)
{
    changeAt(m_at, after, what);
}

void SoundWindow::addMark(double from, double to, int lane)
{
    if (m_at < 0)
        return;
    takeMark();
    SoundFile file = m_project.file(m_at);
    SoundMark one;
    one.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    one.from = from;
    one.to = to;
    one.lane = lane;
    one.labelId = m_editor->isEnabled() ? -1 : m_class->currentData().toInt();
    // Of the class that was used last on this lane.
    for (const SoundMark &other : std::as_const(file.marks)) {
        if (other.lane == lane)
            one.labelId = other.labelId;
    }
    file.marks.append(one);
    file.sort();
    m_view->setSelected(one.id);
    change(file, tr("Mark"));
    selectMark(one.id);
}

void SoundWindow::removeMark()
{
    if (m_at < 0 || m_text->hasFocus())
        return;
    SoundFile file = m_project.file(m_at);
    const int index = file.indexOf(m_view->selected());
    if (index < 0)
        return;
    file.marks.removeAt(index);
    m_view->setSelected(QString());
    change(file, tr("Delete a mark"));
}

void SoundWindow::split()
{
    if (m_at < 0)
        return;
    takeMark();
    SoundFile file = m_project.file(m_at);
    const int index = file.indexOf(m_view->selected());
    const double at = m_view->playhead();
    if (index < 0 || at <= file.marks.at(index).from + 0.02 || at >= file.marks.at(index).to - 0.02) {
        say(tr("Select a mark, and put the red line into it: click on the wave."));
        return;
    }
    SoundMark second = file.marks.at(index);
    second.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    second.from = at;
    // Which words belong where only a person knows: they stay with the first.
    second.text.clear();
    second.origin = TextOrigin();
    file.marks[index].to = at;
    file.marks.append(second);
    file.sort();
    change(file, tr("Cut a mark"));
}

void SoundWindow::stepMark(int by)
{
    if (m_at < 0 || m_project.file(m_at).marks.isEmpty())
        return;
    takeMark();
    const SoundFile &file = m_project.file(m_at);
    const int now = file.indexOf(m_view->selected());
    const int next = now < 0 ? by > 0 ? 0 : int(file.marks.size()) - 1 : std::clamp(now + by, 0, int(file.marks.size()) - 1);
    const SoundMark one = file.marks.at(next);
    selectMark(one.id);
    play(one.from, one.to);
}

void SoundWindow::cutLoudParts()
{
    if (m_at < 0 || m_samples.isEmpty())
        return;
    takeMark();
    SoundFile file = m_project.file(m_at);
    const QVector<QPair<double, double>> parts = m_samples.loudParts();
    int added = 0;
    for (const auto &[from, to] : parts) {
        const bool taken = std::any_of(file.marks.cbegin(), file.marks.cend(), [from = from, to = to](const SoundMark &one) { return one.lane == 0 && one.from < to && one.to > from; });
        if (taken)
            continue;
        SoundMark one;
        one.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        one.from = from;
        one.to = to;
        file.marks.append(one);
        ++added;
    }
    file.sort();
    change(file, tr("Find loud parts"));
    say(tr("%n mark(s) added.", nullptr, added));
}

// ---- speech -------------------------------------------------------------------------------------------------

void SoundWindow::writeAll(bool everyFile)
{
    if (m_writing >= 0) {
        m_toWrite.clear();
        m_transcriber->stop();
        return;
    }
    if (!SpeechServer::Settings::saved().isReady()) {
        editServer(this);
        if (!SpeechServer::Settings::saved().isReady())
            return;
    }
    m_toWrite.clear();
    if (everyFile) {
        for (int i = 0; i < m_project.count(); ++i) {
            if (m_project.file(i).marks.isEmpty() && !m_project.file(i).done)
                m_toWrite << i;
        }
    } else if (m_at >= 0) {
        m_toWrite << m_at;
    }
    if (m_toWrite.isEmpty()) {
        say(tr("There is no recording without marks."));
        return;
    }
    m_write->setText(tr("Stop Writing"));
    writeNextFile();
}

void SoundWindow::writeNextFile()
{
    if (m_toWrite.isEmpty()) {
        m_writing = -1;
        m_write->setText(tr("Write Down"));
        return;
    }
    m_writing = m_toWrite.takeFirst();
    if (m_writing == m_at && !m_samples.isEmpty())
        m_transcriber->write(m_samples, SpeechServer::Settings::saved());
    else
        m_writeLoader->load(m_project.pathOf(m_writing));
}

void SoundWindow::dropWriting()
{
    // First, because stop() hands over at once what has come so far.
    m_toWrite.clear();
    m_writing = -1;
    m_partAt = -1;
    m_writeLoader->stop();
    m_transcriber->stop();
    m_write->setText(tr("Write Down"));
}

void SoundWindow::takeWritten(const QVector<SoundMark> &marks, const QString &error)
{
    if (m_writing < 0)
        return;
    if (!marks.isEmpty()) {
        takeMark();
        SoundFile file = m_project.file(m_writing);
        // Drafts of an earlier time give way; what a person wrote or checked stays.
        file.marks.removeIf([](const SoundMark &one) { return !one.text.isEmpty() && one.origin.isDraft(); });
        for (const SoundMark &one : marks) {
            const bool there = std::any_of(file.marks.cbegin(), file.marks.cend(), [&one](const SoundMark &other) {
                return other.lane == one.lane && !other.text.isEmpty() && std::min(other.to, one.to) - std::max(other.from, one.from) > 0.5 * one.seconds();
            });
            if (!there)
                file.marks.append(one);
        }
        file.sort();
        changeAt(m_writing, file, tr("Write down"));
    }
    say(!error.isEmpty() ? error : tr("%n sentence(s) written down. They are drafts: go through them with Ctrl+Down.", nullptr, int(marks.size())));
    if (!error.isEmpty() && marks.isEmpty())
        m_toWrite.clear();         // the server is gone, or the model does not fit
    writeNextFile();
}

void SoundWindow::editServer(QWidget *parent)
{
    SpeechServer::Settings settings = SpeechServer::Settings::saved();
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("speechServerDialog"));
    dialog.setWindowTitle(tr("Speech Server"));
    auto *intro = new QLabel(tr("A speech model on your own computer or network writes down recordings, and what you speak instead of typing. "
                                "<a href=\"https://github.com/0xShug0/audio.cpp\">audio.cpp</a> has models for many languages, and tells voices apart. Recordings stay on your network."), &dialog);
    intro->setWordWrap(true);
    intro->setOpenExternalLinks(true);
    auto *url = new QLineEdit(settings.url, &dialog);
    offerComputers(url, 8080, QStringLiteral("/v1"));
    auto *model = new QComboBox(&dialog), *speakers = new QComboBox(&dialog);
    for (QComboBox *box : {model, speakers})
        box->setEditable(true);
    model->setEditText(settings.model);
    speakers->setEditText(settings.speakersModel);
    speakers->setToolTip(tr("Only for models that do not say themselves who speaks, for example Sortformer. Empty: voices are not told apart."));
    auto *language = new QLineEdit(settings.language, &dialog);
    language->setPlaceholderText(tr("empty: the model finds out; or en, hi ..."));
    auto *look = new QPushButton(tr("Look"), &dialog);
    auto *state = new QLabel(&dialog);
    state->setWordWrap(true);
    auto *row = new QHBoxLayout;
    row->addWidget(url, 1);
    row->addWidget(look);
    auto *form = new QFormLayout;
    form->addRow(tr("Address:"), row);
    form->addRow(tr("Model:"), model);
    form->addRow(tr("Model for voices:"), speakers);
    form->addRow(tr("Language:"), language);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(intro);
    layout->addLayout(form);
    layout->addWidget(state);
    layout->addWidget(buttons);
    dialog.resize(520, 260);
    SpeechServer server;
    const auto ask = [&] {
        SpeechServer::Settings there;
        there.url = url->text().trimmed();
        state->setText(tr("Asking..."));
        server.listModels(there, [&](const QStringList &names, const QString &error) {
            state->setText(error.isEmpty() ? tr("It answers, and has: %1").arg(names.join(QStringLiteral(", "))) : error);
            for (QComboBox *box : {model, speakers}) {
                const QString before = box->currentText();
                box->clear();
                box->addItems(names);
                box->setEditText(before.isEmpty() && box == model ? names.value(0) : before);
            }
        });
    };
    connect(look, &QPushButton::clicked, &dialog, ask);
    connect(url, &QLineEdit::editingFinished, &dialog, ask);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QTimer::singleShot(0, &dialog, ask);
    if (dialog.exec() != QDialog::Accepted)
        return;
    settings.url = url->text().trimmed();
    settings.model = model->currentText().trimmed();
    settings.speakersModel = speakers->currentText().trimmed();
    settings.language = language->text().trimmed();
    settings.save();
}

// ---- playing --------------------------------------------------------------------------------------------------

void SoundWindow::play(double from, double to)
{
#ifdef PICANNOTATE_WITH_MULTIMEDIA
    if (m_at < 0)
        return;
    m_playTo = to;
    m_player->setPosition(qint64(from * 1000.0));
    m_player->play();
#else
    m_view->setPlayhead(from, true);
    Q_UNUSED(to);
#endif
}

void SoundWindow::stopPlaying()
{
#ifdef PICANNOTATE_WITH_MULTIMEDIA
    m_player->pause();
#endif
    m_playTo = -1.0;
}

// ---- classes, files ---------------------------------------------------------------------------------------------

void SoundWindow::editClasses()
{
    takeMark();
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("soundClassesDialog"));
    dialog.setWindowTitle(tr("Classes and Lanes"));
    auto *list = new QListWidget(&dialog);
    auto *add = new QPushButton(tr("Add..."), &dialog), *change = new QPushButton(tr("Change..."), &dialog), *remove = new QPushButton(tr("Delete"), &dialog);
    auto *lanes = new QLineEdit(m_project.lanes().join(QStringLiteral(", ")), &dialog);
    lanes->setToolTip(tr("Lines below each other, with commas between: marks on different lanes may overlap"));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto *column = new QVBoxLayout;
    for (QPushButton *button : {add, change, remove})
        column->addWidget(button);
    column->addStretch();
    auto *row = new QHBoxLayout;
    row->addWidget(list, 1);
    row->addLayout(column);
    auto *form = new QFormLayout;
    form->addRow(tr("Lanes:"), lanes);
    auto *layout = new QVBoxLayout(&dialog);
    layout->addLayout(row, 1);
    layout->addLayout(form);
    layout->addWidget(buttons);
    const auto fill = [&] {
        list->clear();
        for (const LabelClass &label : std::as_const(m_project).classes().classes()) {
            QPixmap colour(12, 12);
            colour.fill(label.color);
            auto *item = new QListWidgetItem(colour, label.name, list);
            item->setData(Qt::UserRole, label.id);
        }
    };
    fill();
    connect(add, &QPushButton::clicked, &dialog, [&] {
        ClassEditDialog edit(&m_project.classes(), ClassEditDialog::Mode::Add, &dialog);
        edit.hideShapes();
        if (edit.exec() != QDialog::Accepted)
            return;
        const int id = m_project.classes().addClass(edit.className(), edit.color());
        m_project.classes().setClassFields(id, edit.fields());
        m_classesChanged = true;
        fill();
    });
    connect(change, &QPushButton::clicked, &dialog, [&] {
        const LabelClass *label = list->currentItem() ? std::as_const(m_project).classes().findClass(list->currentItem()->data(Qt::UserRole).toInt()) : nullptr;
        if (!label)
            return;
        const int id = label->id;
        ClassEditDialog edit(&m_project.classes(), ClassEditDialog::Mode::Edit, &dialog);
        edit.hideShapes();
        edit.setClass(id, label->name, label->color, label->allowedTypes, label->keypointTemplateId);
        edit.setFields(label->fields);
        if (edit.exec() != QDialog::Accepted)
            return;
        LabelClass wanted = *label;
        wanted.name = edit.className();
        wanted.color = edit.color();
        wanted.fields = edit.fields();
        changeClass(wanted);
        fill();
    });
    connect(remove, &QPushButton::clicked, &dialog, [&] {
        if (!list->currentItem())
            return;
        const int id = list->currentItem()->data(Qt::UserRole).toInt();
        int used = 0;
        for (int i = 0; i < m_project.count(); ++i) {
            for (const SoundMark &one : m_project.file(i).marks)
                used += one.labelId == id ? 1 : 0;
        }
        if (used > 0) {
            QMessageBox::information(&dialog, dialog.windowTitle(), tr("%n mark(s) have this class. Give them another one first.", nullptr, used));
            return;
        }
        m_project.classes().removeClass(id);
        m_classesChanged = true;
        fill();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.exec();
    QStringList names;
    for (const QString &name : lanes->text().split(QLatin1Char(','))) {
        if (!name.simplified().isEmpty())
            names << name.simplified();
    }
    int highest = 0;
    for (int i = 0; i < m_project.count(); ++i) {
        for (const SoundMark &one : m_project.file(i).marks)
            highest = std::max(highest, one.lane);
    }
    if (names.size() <= highest)
        say(tr("There are marks on lane %1, so there have to be as many lanes.").arg(highest + 1));
    else if (names != m_project.lanes()) {
        m_project.setLanes(names);
        m_classesChanged = true;
    }
    refresh();
}

void SoundWindow::exportLabels()
{
    takeMark();
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("soundExportDialog"));
    dialog.setWindowTitle(tr("Export Labels of Recordings"));
    auto *kind = new QComboBox(&dialog);
    const QVector<SoundExport::FormatInfo> formats = SoundExport::formats();
    for (const SoundExport::FormatInfo &one : formats)
        kind->addItem(one.name);
    auto *about = new QLabel(formats.first().about, &dialog);
    about->setWordWrap(true);
    auto *done = new QCheckBox(tr("Only recordings that are done"), &dialog);
    auto *drafts = new QCheckBox(tr("Also texts that nobody has checked"), &dialog);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Choose a Folder..."));
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(kind);
    layout->addWidget(about);
    layout->addWidget(done);
    layout->addWidget(drafts);
    layout->addWidget(buttons);
    dialog.resize(440, 220);
    connect(kind, &QComboBox::currentIndexChanged, &dialog, [&](int index) { about->setText(formats.at(index).about); });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;
    SoundExport::Options options;
    options.folder = FileChooser::getExistingDirectory(this, tr("Folder for the Export"), RecentPaths::dir(RecentPaths::Exports));
    if (options.folder.isEmpty())
        return;
    options.onlyDone = done->isChecked();
    options.drafts = drafts->isChecked();
    // Not aside: reading recordings needs the event loop of this thread.
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const IoReport report = SoundExport::save(m_project, formats.at(kind->currentIndex()).format, options);
    QApplication::restoreOverrideCursor();
    if (!report.ok) {
        QMessageBox::warning(this, dialog.windowTitle(), report.error);
        return;
    }
    RecentPaths::remember(RecentPaths::Exports, options.folder);
    QMessageBox::information(this, dialog.windowTitle(), tr("%1 marks of %2 recordings are in %3.").arg(report.shapes).arg(report.frames).arg(QDir::toNativeSeparators(options.folder))
                                                             + (report.notes.isEmpty() && report.warnings.isEmpty() ? QString() : QStringLiteral("\n\n") + (report.notes + report.warnings).join(QLatin1Char('\n'))));
}

void SoundWindow::importLabels()
{
    const QStringList paths = FileChooser::getOpenFileNames(this, tr("Import Labels"), RecentPaths::dir(RecentPaths::Datasets), tr("Labels of recordings (*.tsv *.txt *.srt *.vtt *.rttm)"));
    if (paths.isEmpty())
        return;
    takeMark();
    SoundProject after = m_project;
    int count = 0;
    QStringList errors;
    for (const QString &path : paths) {
        QString error;
        const int read = SoundExport::read(&after, path, &error);
        if (read < 0)
            errors << QStringLiteral("%1: %2").arg(QFileInfo(path).fileName(), error);
        else
            count += read;
    }
    // Classes first, so that undo of the marks leaves nothing without its class.
    m_project.classes() = after.classes();
    m_undo->beginMacro(tr("Import labels"));
    for (int i = 0; i < after.count(); ++i)
        changeAt(i, after.file(i), tr("Import labels"));
    m_undo->endMacro();
    m_classesChanged = m_classesChanged || count > 0;
    refresh();
    if (!errors.isEmpty())
        QMessageBox::warning(this, tr("Import Labels"), errors.join(QLatin1Char('\n')));
    say(tr("%n mark(s) read.", nullptr, count));
}
