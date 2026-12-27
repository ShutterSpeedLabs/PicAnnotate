#include "textwindow.h"

#include "filechooser.h"
#include "progressrunner.h"
#include "serverchooser.h"
#include "theme.h"

#include "../ai/aiservices.h"
#include "../remote/remotedisk.h"

#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTableWidget>
#include <QTimer>
#include <QToolBar>
#include <QUndoCommand>
#include <QUndoStack>
#include <QVBoxLayout>

namespace {

const QString kGroup = QStringLiteral("textQuestions");
constexpr int kDraftRole = Qt::UserRole + 1;

class SetText : public QUndoCommand
{
public:
    SetText(std::function<void(int, const TextFile &)> set, int index, const TextFile &before, const TextFile &after, const QString &text)
        : QUndoCommand(text), m_set(std::move(set)), m_index(index), m_before(before), m_after(after)
    {
    }
    void undo() override { m_set(m_index, m_before); }
    void redo() override { m_set(m_index, m_after); }

private:
    std::function<void(int, const TextFile &)> m_set;
    int m_index;
    TextFile m_before;
    TextFile m_after;
};

} // namespace

// ---- what to suggest ---------------------------------------------------------------------------

SuggestQuestionsDialog::SuggestQuestionsDialog(int texts, bool hasCurrent, QWidget *parent)
    : QDialog(parent)
    , m_count(new QSpinBox(this))
    , m_english(new QCheckBox(tr("English"), this))
    , m_hindi(new QCheckBox(tr("Hindi"), this))
    , m_about(new QLineEdit(this))
    , m_this(new QRadioButton(tr("This text"), this))
    , m_all(new QRadioButton(tr("All %n text(s)", nullptr, texts), this))
    , m_onlyMissing(new QCheckBox(tr("Leave out texts that have questions already"), this))
    , m_chooser(new ServerChooser(this))
    , m_why(new QLabel(this))
    , m_start(nullptr)
{
    setWindowTitle(tr("Suggest Questions"));
    auto *intro = new QLabel(tr("A language model reads the texts and writes questions with their answers. They stay marked as suggestions, and out of every export, until you accept or correct them."), this);
    intro->setWordWrap(true);
    m_count->setRange(1, 30);
    m_count->setSuffix(tr(" for each text"));
    m_count->setToolTip(tr("Long texts are read in parts and get more"));
    m_about->setPlaceholderText(tr("For example: handbook of our company, for new workers"));
    m_why->setWordWrap(true);

    QSettings settings;
    settings.beginGroup(kGroup);
    m_count->setValue(settings.value(QStringLiteral("count"), 5).toInt());
    m_english->setChecked(settings.value(QStringLiteral("english"), true).toBool());
    m_hindi->setChecked(settings.value(QStringLiteral("hindi"), false).toBool());
    m_about->setText(settings.value(QStringLiteral("about")).toString());
    m_onlyMissing->setChecked(settings.value(QStringLiteral("onlyMissing"), true).toBool());
    m_this->setEnabled(hasCurrent);
    (hasCurrent ? m_this : m_all)->setChecked(true);    // all of them only when it is asked for
    m_chooser->setSettings(ChatServer::Settings::saved());

    auto *languages = new QHBoxLayout;
    languages->addWidget(m_english);
    languages->addWidget(m_hindi);
    languages->addStretch(1);
    auto *which = new QHBoxLayout;
    which->addWidget(m_this);
    which->addWidget(m_all);
    which->addStretch(1);
    auto *form = new QFormLayout;
    form->addRow(tr("Questions:"), m_count);
    form->addRow(tr("Languages:"), languages);
    form->addRow(tr("About the texts:"), m_about);
    form->addRow(tr("For:"), which);
    form->addRow(QString(), m_onlyMissing);
    form->addRow(m_chooser);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_start = buttons->button(QDialogButtonBox::Ok);
    m_start->setText(tr("Suggest"));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addLayout(form);
    layout->addWidget(m_why);
    layout->addStretch(1);
    layout->addWidget(buttons);
    resize(540, sizeHint().height());
    for (QCheckBox *box : {m_english, m_hindi})
        connect(box, &QCheckBox::toggled, this, &SuggestQuestionsDialog::check);
    connect(m_chooser, &ServerChooser::changed, this, &SuggestQuestionsDialog::check);
    check();
}

TextQuestionRun::Options SuggestQuestionsDialog::options() const
{
    TextQuestionRun::Options options;
    options.questions = m_count->value();
    options.languages.clear();
    if (m_english->isChecked())
        options.languages << QStringLiteral("en");
    if (m_hindi->isChecked())
        options.languages << QStringLiteral("hi");
    options.about = m_about->text().trimmed();
    // For the text that is open, more is what was asked for.
    options.onlyMissing = m_all->isChecked() && m_onlyMissing->isChecked();
    return options;
}

ChatServer::Settings SuggestQuestionsDialog::server() const { return m_chooser->settings(); }
bool SuggestQuestionsDialog::onlyThis() const { return m_this->isChecked(); }

void SuggestQuestionsDialog::check()
{
    QString why;
    if (!m_english->isChecked() && !m_hindi->isChecked())
        why = tr("Tick a language.");
    else if (server().model.isEmpty())
        why = tr("Choose a model.");
    else
        ChatServer::mayAsk(server(), &why);
    m_why->setText(why);
    m_start->setEnabled(why.isEmpty());
}

void SuggestQuestionsDialog::accept()
{
    const ChatServer::Settings chosen = server();
    if (!ChatServer::isLocal(QUrl(chosen.target().url))
        && QMessageBox::question(this, windowTitle(), tr("The texts are sent to %1 on the internet, which may cost money. Go on?").arg(chosen.target().name)) != QMessageBox::Yes) {
        return;
    }
    QSettings settings;
    settings.beginGroup(kGroup);
    settings.setValue(QStringLiteral("count"), m_count->value());
    settings.setValue(QStringLiteral("english"), m_english->isChecked());
    settings.setValue(QStringLiteral("hindi"), m_hindi->isChecked());
    settings.setValue(QStringLiteral("about"), m_about->text());
    settings.setValue(QStringLiteral("onlyMissing"), m_onlyMissing->isChecked());
    settings.endGroup();
    chosen.save();
    QDialog::accept();
}

// ---- the window --------------------------------------------------------------------------------

TextWindow::TextWindow(QWidget *parent)
    : QMainWindow(parent, Qt::Window)
    , m_undo(new QUndoStack(this))
    , m_run(new TextQuestionRun(this))
    , m_files(new QListWidget(this))
    , m_text(new QPlainTextEdit(this))
    , m_pairs(new QTableWidget(0, 3, this))
    , m_editor(new QWidget(this))
    , m_question(new QPlainTextEdit(this))
    , m_answer(new QPlainTextEdit(this))
    , m_language(new QComboBox(this))
    , m_origin(new QLabel(this))
    , m_done(new QCheckBox(tr("This text is done"), this))
    , m_progress(new QProgressBar(this))
    , m_stop(new QPushButton(tr("Stop"), this))
    , m_state(new QLabel(this))
{
    setObjectName(QStringLiteral("textWindow"));
    setWindowTitle(tr("Texts[*]"));
    m_files->setObjectName(QStringLiteral("textFiles"));
    m_pairs->setObjectName(QStringLiteral("textPairs"));
    m_question->setObjectName(QStringLiteral("textQuestion"));
    m_answer->setObjectName(QStringLiteral("textAnswer"));
    m_text->setReadOnly(true);
    m_text->setPlaceholderText(tr("Open a folder of texts. A language model can then suggest questions with answers, to train another one with."));
    m_pairs->setHorizontalHeaderLabels({tr("Question"), tr("Answer"), tr("State")});
    m_pairs->verticalHeader()->hide();
    m_pairs->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_pairs->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_pairs->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_pairs->setSelectionMode(QAbstractItemView::SingleSelection);
    m_pairs->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_question->setMaximumHeight(80);
    m_question->setTabChangesFocus(true);
    m_answer->setTabChangesFocus(true);
    for (const char *code : {"en", "hi", "de", "es", "fr", "it", "pt", "nl"})
        m_language->addItem(languageDisplayName(QLatin1String(code)), QLatin1String(code));

    auto *form = new QFormLayout(m_editor);
    form->addRow(tr("Question:"), m_question);
    form->addRow(tr("Answer:"), m_answer);
    form->addRow(tr("Language:"), m_language);
    form->addRow(QString(), m_origin);
    auto *right = new QSplitter(Qt::Vertical, this);
    right->addWidget(m_pairs);
    right->addWidget(m_editor);
    right->setStretchFactor(0, 3);
    right->setStretchFactor(1, 2);
    auto *middle = new QSplitter(this);
    middle->addWidget(m_text);
    middle->addWidget(right);
    middle->setStretchFactor(0, 1);
    middle->setStretchFactor(1, 1);
    setCentralWidget(middle);

    auto *left = new QWidget(this);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->addWidget(m_files, 1);
    leftLayout->addWidget(m_done);
    auto *dock = new QDockWidget(tr("Texts"), this);
    dock->setObjectName(QStringLiteral("textFilesDock"));
    dock->setWidget(left);
    addDockWidget(Qt::LeftDockWidgetArea, dock);
    m_progress->setMaximumWidth(220);
    statusBar()->addWidget(m_state, 1);
    statusBar()->addPermanentWidget(m_progress);
    statusBar()->addPermanentWidget(m_stop);
    m_progress->hide();
    m_stop->hide();
    setupActions();
    resize(1200, 760);

    connect(m_files, &QListWidget::currentRowChanged, this, [this](int row) {
        if (!m_filling && row >= 0)
            goTo(row);
    });
    connect(m_pairs, &QTableWidget::itemSelectionChanged, this, [this] {
        if (m_filling || m_pairs->currentRow() < 0 || !m_pairs->item(m_pairs->currentRow(), 0))
            return;
        const QString wanted = m_pairs->item(m_pairs->currentRow(), 0)->data(Qt::UserRole).toString();
        takePair();
        m_pair = wanted;
        refresh();
    });
    // What is typed is one step when somebody stops typing, not one for every letter.
    auto *typed = new QTimer(this);
    typed->setSingleShot(true);
    typed->setInterval(900);
    for (QPlainTextEdit *edit : {m_question, m_answer}) {
        connect(edit, &QPlainTextEdit::textChanged, this, [this, typed] {
            if (!m_filling)
                typed->start();
        });
    }
    connect(typed, &QTimer::timeout, this, &TextWindow::takePair);
    connect(m_language, &QComboBox::activated, this, &TextWindow::takePair);
    connect(m_done, &QCheckBox::clicked, this, [this](bool on) {
        takePair();
        if (m_at < 0)
            return;
        TextFile file = m_project.file(m_at);
        file.done = on;
        changeAt(m_at, file, on ? tr("Done") : tr("Not done"));
    });
    connect(m_undo, &QUndoStack::cleanChanged, this, [this] { setWindowModified(hasUnsaved()); });
    connect(m_run, &TextQuestionRun::suggested, this, &TextWindow::takeSuggested);
    connect(m_run, &TextQuestionRun::progress, this, [this](int done, int total) {
        m_progress->setRange(0, total);
        m_progress->setValue(done);
        say(tr("Text %1 of %2 read").arg(done).arg(total));
    });
    connect(m_run, &TextQuestionRun::finished, this, &TextWindow::runEnded);
    connect(m_stop, &QPushButton::clicked, m_run, &TextQuestionRun::stop);
    refresh();
    Theme::applyWindowChrome(this);
}

TextWindow::~TextWindow()
{
    m_undo->disconnect(this);
    m_run->disconnect(this);
}

void TextWindow::say(const QString &text) { m_state->setText(text); }

void TextWindow::setupActions()
{
    auto *bar = addToolBar(tr("Texts"));
    bar->setObjectName(QStringLiteral("textBar"));
    bar->setMovable(false);
    const auto action = [this, bar](const QString &text, const char *name, const QKeySequence &keys, const QString &tip, auto handler) {
        auto *one = new QAction(text, this);
        one->setObjectName(QString::fromLatin1(name));
        one->setShortcut(keys);
        one->setToolTip(keys.isEmpty() ? tip : QStringLiteral("%1 (%2)").arg(tip, keys.toString(QKeySequence::NativeText)));
        connect(one, &QAction::triggered, this, handler);
        bar->addAction(one);
        return one;
    };
    action(tr("Open Folder..."), "textOpenFolder", {}, tr("A folder of texts: .txt, .md, .rst"), [this] {
        const QString folder = FileChooser::getExistingDirectory(this, tr("Open a Folder of Texts"), m_project.folder());
        if (!folder.isEmpty() && mayClose())
            openFolder(folder);
    });
    action(tr("Open Project..."), "textOpenProject", QKeySequence::Open, tr("A project of texts that was saved"), [this] {
        const QString file = FileChooser::getOpenFileName(this, tr("Open a Project of Texts"), m_project.folder(), tr("Projects of texts (*.json)"));
        if (!file.isEmpty() && mayClose())
            openProject(file);
    });
    action(tr("Save"), "textSave", QKeySequence::Save, tr("Save the questions; the texts are not changed"), [this] { save(m_file); });
    bar->addSeparator();
    auto *undo = m_undo->createUndoAction(this);
    undo->setShortcut(QKeySequence::Undo);
    auto *redo = m_undo->createRedoAction(this);
    redo->setShortcut(QKeySequence::Redo);
    addAction(undo);
    addAction(redo);
    bar->addAction(undo);
    bar->addAction(redo);
    bar->addSeparator();
    m_suggest = action(tr("Suggest Questions..."), "textSuggest", QKeySequence(QStringLiteral("Ctrl+D")), tr("Have a language model write questions with answers"), [this] { askForSuggestions(); });
    action(tr("Add"), "textAdd", QKeySequence::New, tr("A question of your own"), [this] { addPair(); });
    m_remove = action(tr("Delete"), "textRemove", QKeySequence(QStringLiteral("Ctrl+Delete")), tr("Delete this question"), [this] { removePair(); });
    m_accept = action(tr("Accept"), "textAccept", QKeySequence(QStringLiteral("Ctrl+Return")), tr("This one is right; on to the next"), [this] { accept(false); });
    m_acceptAll = action(tr("Accept All Here"), "textAcceptAll", QKeySequence(QStringLiteral("Ctrl+Shift+Return")), tr("Every suggestion for this text is right"), [this] { accept(true); });
    action(tr("Next Suggestion"), "textNext", QKeySequence(QStringLiteral("F8")), tr("On to the next one that nobody has checked, in any text"), [this] { nextDraft(); });
    bar->addSeparator();
    action(tr("Export..."), "textExport", QKeySequence(QStringLiteral("Ctrl+E")), tr("Files to fine-tune a language model with"), [this] { exportPairs(); });
}

bool TextWindow::hasUnsaved() const { return !m_undo->isClean(); }

bool TextWindow::openFolder(const QString &folder)
{
    if (!FileChooser::connectTo(this, folder))
        return false;
    // A project that lies beside the texts goes on where it was.
    const QString saved = TextProject::besideName(folder);
    if (TextProject::isTextProject(saved))
        return openProject(saved);
    TextProject project;
    QString error;
    if (!project.openFolder(folder, &error)) {
        QMessageBox::information(this, tr("Texts"), error);
        return false;
    }
    opened(project, QString());
    return true;
}

bool TextWindow::openProject(const QString &file)
{
    TextProject project;
    QString error;
    if (!project.load(file, &error)) {
        QMessageBox::warning(this, tr("Texts"), error);
        return false;
    }
    opened(project, file);
    return true;
}

void TextWindow::take(const TextProject &project, const QString &file) { opened(project, file); }

void TextWindow::opened(const TextProject &project, const QString &file)
{
    if (m_run->isRunning())
        m_run->stop();
    m_project = project;
    m_file = file;
    m_undo->clear();
    m_pair.clear();
    m_at = -1;
    fillFiles();
    setWindowTitle(tr("Texts: %1[*]").arg(file.isEmpty() ? QDir(project.folder()).dirName() : QFileInfo(file).fileName()));
    if (m_project.count() > 0)
        goTo(0);
    say(tr("%n text(s)", nullptr, m_project.count()) + (m_project.pairCount() > 0 ? tr(", %n question(s)", nullptr, m_project.pairCount()) : QString()));
}

bool TextWindow::save(const QString &given)
{
    takePair();
    QString file = given.isEmpty() ? m_file : given;
    if (file.isEmpty()) {
        // Beside the folder, where opening it finds the questions again; nothing goes into it.
        file = FileChooser::getSaveFileName(this, tr("Save Project of Texts"), TextProject::besideName(m_project.folder()), tr("Projects of texts (*.json)"));
        if (file.isEmpty())
            return false;
    }
    QString error;
    if (!m_project.save(file, &error)) {
        QMessageBox::warning(this, tr("Texts"), error);
        return false;
    }
    m_file = file;
    m_undo->setClean();
    setWindowTitle(tr("Texts: %1[*]").arg(QFileInfo(file).fileName()));
    setWindowModified(false);
    say(tr("Saved to %1").arg(RemoteDisk::shown(file)));
    return true;
}

void TextWindow::fillFiles()
{
    m_filling = true;
    m_files->clear();
    for (int i = 0; i < m_project.count(); ++i)
        m_files->addItem(QString());
    m_files->setCurrentRow(m_at);
    m_filling = false;
}

void TextWindow::goTo(int index)
{
    if (index < 0 || index >= m_project.count())
        return;
    if (index != m_at) {
        takePair();
        m_at = index;
        m_pair = m_project.file(index).pairs.isEmpty() ? QString() : m_project.file(index).pairs.first().id;
        QString error;
        const QString text = m_project.textOf(index, &error);
        m_text->setPlainText(error.isEmpty() ? text : error);
    }
    refresh();
}

int TextWindow::pairRow() const
{
    if (m_at < 0)
        return -1;
    const QVector<TextPair> &pairs = m_project.file(m_at).pairs;
    for (int i = 0; i < pairs.size(); ++i) {
        if (pairs.at(i).id == m_pair)
            return i;
    }
    return -1;
}

void TextWindow::refresh()
{
    m_filling = true;
    for (int i = 0; i < m_project.count() && i < m_files->count(); ++i) {
        const TextFile &file = m_project.file(i);
        const int drafts = file.drafts();
        QString text = file.name;
        if (!file.pairs.isEmpty())
            text += drafts > 0 ? tr("  (%1, %2 to check)").arg(file.pairs.size()).arg(drafts) : QStringLiteral("  (%1)").arg(file.pairs.size());
        if (file.done)
            text = QStringLiteral("\u2713 ") + text;
        if (m_files->item(i)->text() != text)
            m_files->item(i)->setText(text);
        m_files->item(i)->setForeground(drafts > 0 ? QColor(0xf0, 0xb9, 0x5a) : palette().color(QPalette::Text));
    }
    m_files->setCurrentRow(m_at);
    const TextFile file = m_at >= 0 ? m_project.file(m_at) : TextFile();
    m_pairs->setRowCount(int(file.pairs.size()));
    for (int row = 0; row < file.pairs.size(); ++row) {
        const TextPair &pair = file.pairs.at(row);
        const QStringList cells{pair.question, pair.answer.simplified(), pair.origin.isDraft() ? tr("to check") : tr("checked")};
        for (int column = 0; column < 3; ++column) {
            auto *item = new QTableWidgetItem(cells.at(column));
            item->setData(Qt::UserRole, pair.id);
            item->setData(kDraftRole, pair.origin.isDraft());
            item->setToolTip(column == 1 ? pair.answer : cells.at(column));
            if (pair.origin.isDraft())
                item->setForeground(QColor(0xf0, 0xb9, 0x5a));
            m_pairs->setItem(row, column, item);
        }
    }
    const int row = pairRow();
    m_pairs->setCurrentCell(row, 0);
    m_done->setEnabled(m_at >= 0);
    m_done->setChecked(file.done);
    m_filling = false;
    showPair();
    setWindowModified(hasUnsaved());
    m_suggest->setEnabled(m_project.count() > 0 && !m_run->isRunning());
    m_acceptAll->setEnabled(file.drafts() > 0);
}

void TextWindow::showPair()
{
    const int row = pairRow();
    m_filling = true;
    m_editor->setEnabled(row >= 0);
    const TextPair pair = row >= 0 ? m_project.file(m_at).pairs.at(row) : TextPair();
    // Not while somebody types in it: the cursor would jump.
    if (m_question->toPlainText() != pair.question)
        m_question->setPlainText(pair.question);
    if (m_answer->toPlainText() != pair.answer)
        m_answer->setPlainText(pair.answer);
    int language = m_language->findData(pair.language);
    if (language < 0) {
        m_language->addItem(languageDisplayName(pair.language), pair.language);
        language = m_language->count() - 1;
    }
    m_language->setCurrentIndex(language);
    m_origin->setText(row < 0 ? QString()
                      : pair.origin.writer == TextOrigin::Writer::Model
                          ? (pair.origin.isDraft() ? tr("Suggested by %1. Accept it, or correct it.").arg(pair.origin.model) : tr("Suggested by %1, and checked.").arg(pair.origin.model))
                          : tr("Written by hand."));
    m_accept->setEnabled(row >= 0 && pair.origin.isDraft());
    m_remove->setEnabled(row >= 0);
    m_filling = false;
}

void TextWindow::takePair()
{
    const int row = pairRow();
    if (m_filling || row < 0)
        return;
    TextFile file = m_project.file(m_at);
    TextPair &pair = file.pairs[row];
    const TextPair before = pair;
    pair.question = m_question->toPlainText();
    pair.answer = m_answer->toPlainText();
    pair.language = m_language->currentData().toString();
    if (pair == before)
        return;
    pair.origin.reviewed = true;    // whoever corrects it has read it
    changeAt(m_at, file, tr("Edit a question"));
}

void TextWindow::changeAt(int index, const TextFile &after, const QString &what)
{
    if (index < 0 || index >= m_project.count() || m_project.file(index) == after)
        return;
    m_undo->push(new SetText([this](int i, const TextFile &file) {
        m_project.setFile(i, file);
        refresh();
    }, index, m_project.file(index), after, what));
}

void TextWindow::addPair()
{
    if (m_at < 0)
        return;
    takePair();
    TextFile file = m_project.file(m_at);
    const TextPair pair = TextPair::make(QString(), QString(), m_language->currentData().toString());
    file.pairs.append(pair);
    m_pair = pair.id;
    changeAt(m_at, file, tr("Add a question"));
    m_question->setFocus();
}

void TextWindow::removePair()
{
    const int row = pairRow();
    if (row < 0)
        return;
    TextFile file = m_project.file(m_at);
    file.pairs.removeAt(row);
    m_pair = file.pairs.isEmpty() ? QString() : file.pairs.at(std::min<int>(row, file.pairs.size() - 1)).id;
    changeAt(m_at, file, tr("Delete a question"));
}

void TextWindow::accept(bool all)
{
    takePair();
    const int row = pairRow();
    if (m_at < 0 || (!all && row < 0))
        return;
    TextFile file = m_project.file(m_at);
    for (int i = 0; i < file.pairs.size(); ++i) {
        if (all || i == row)
            file.pairs[i].origin.reviewed = true;
    }
    // On to the next one of this text that is to be checked.
    for (int k = 1; k <= file.pairs.size() && !all; ++k) {
        const TextPair &next = file.pairs.at((row + k) % file.pairs.size());
        if (next.origin.isDraft()) {
            m_pair = next.id;
            break;
        }
    }
    changeAt(m_at, file, all ? tr("Accept all suggestions for a text") : tr("Accept a suggestion"));
}

void TextWindow::nextDraft()
{
    takePair();
    const int row = pairRow();
    for (int k = 0; k <= m_project.count(); ++k) {
        const int index = (std::max(0, m_at) + k) % std::max(1, m_project.count());
        if (index >= m_project.count())
            break;
        const QVector<TextPair> &pairs = m_project.file(index).pairs;
        for (int i = k == 0 ? row + 1 : 0; i < pairs.size(); ++i) {
            if (pairs.at(i).origin.isDraft()) {
                goTo(index);
                m_pair = pairs.at(i).id;
                refresh();
                return;
            }
        }
    }
    say(tr("Nothing is left to check."));
}

bool TextWindow::suggest(const QList<int> &files, const TextQuestionRun::Options &options, const ChatServer::Settings &server, QString *error)
{
    takePair();
    if (!m_run->start(m_project, files, options, server, error))
        return false;
    m_progress->setRange(0, 0);
    m_progress->show();
    m_stop->show();
    say(tr("The model reads the first text. That can take longer, as it is loaded."));
    refresh();
    return true;
}

void TextWindow::askForSuggestions()
{
    if (m_project.count() == 0 || m_run->isRunning())
        return;
    SuggestQuestionsDialog dialog(m_project.count(), m_at >= 0, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    QList<int> files;
    if (dialog.onlyThis()) {
        files << m_at;
    } else {
        for (int i = 0; i < m_project.count(); ++i)
            files << i;
    }
    QString error;
    if (!suggest(files, dialog.options(), dialog.server(), &error))
        QMessageBox::information(this, tr("Suggest Questions"), error);
}

void TextWindow::takeSuggested(int index, const QVector<TextPair> &pairs)
{
    if (index < 0 || index >= m_project.count())
        return;
    if (index == m_at)
        takePair();
    TextFile file = m_project.file(index);
    file.pairs += pairs;
    if (index == m_at && m_pair.isEmpty())
        m_pair = pairs.first().id;
    changeAt(index, file, tr("Suggested questions"));
}

void TextWindow::runEnded()
{
    m_progress->hide();
    m_stop->hide();
    const TextQuestionRun::Summary &now = m_run->summary();
    QString text = tr("%n question(s) suggested", nullptr, now.pairs) + tr(" for %n text(s).", nullptr, now.texts);
    if (now.stopped)
        text = tr("Stopped. ") + text;
    if (!now.error.isEmpty())
        text = tr("Ended early: %1 ").arg(now.error) + text;
    if (now.pairs > 0)
        text += tr(" Check them: Ctrl+Return accepts one, F8 goes to the next.");
    say(text);
    m_state->setToolTip(now.problems.join(QLatin1Char('\n')));
    refresh();
}

void TextWindow::exportPairs()
{
    takePair();
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Export Questions"));
    auto *format = new QComboBox(&dialog);
    for (const TextExport::FormatInfo &one : TextExport::formats())
        format->addItem(one.name, int(one.format));
    auto *about = new QLabel(&dialog);
    about->setWordWrap(true);
    auto *withText = new QCheckBox(tr("Put the text before each question"), &dialog);
    withText->setToolTip(tr("Ticked, the model learns to answer from a text that it is given. Unticked, it learns what the texts say."));
    auto *drafts = new QCheckBox(tr("Also suggestions that nobody has checked (%1)").arg(m_project.draftCount()), &dialog);
    auto *share = new QDoubleSpinBox(&dialog);
    share->setRange(0, 50);
    share->setDecimals(0);
    share->setSuffix(tr(" % of the texts"));
    share->setValue(10);
    const auto show = [&] { about->setText(TextExport::formats().at(format->currentIndex()).about); };
    connect(format, &QComboBox::currentIndexChanged, &dialog, show);
    show();
    auto *form = new QFormLayout;
    form->addRow(tr("Format:"), format);
    form->addRow(QString(), about);
    form->addRow(QString(), withText);
    form->addRow(tr("For validation:"), share);
    form->addRow(QString(), drafts);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Export..."));
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto *layout = new QVBoxLayout(&dialog);
    layout->addLayout(form);
    layout->addWidget(buttons);
    dialog.resize(460, dialog.sizeHint().height());
    if (dialog.exec() != QDialog::Accepted)
        return;
    TextExport::Options options;
    options.folder = FileChooser::getExistingDirectory(this, tr("Export into a Folder"), QFileInfo(m_project.folder()).absolutePath());
    if (options.folder.isEmpty())
        return;
    options.withText = withText->isChecked();
    options.drafts = drafts->isChecked();
    options.validation = share->value() / 100.0;
    IoReport report;
    ProgressRunner::run(this, tr("Export"), tr("Text %1 of %2"), [&](const ProgressRunner::Progress &progress) {
        options.progress = progress;
        report = exportTo(TextExport::Format(format->currentData().toInt()), options);
    });
    if (!report.ok) {
        QMessageBox::warning(this, tr("Export Questions"), report.error);
        return;
    }
    QMessageBox::information(this, tr("Export Questions"), (QStringList{report.summary + QLatin1Char('.')} + report.warnings + report.notes + QStringList{tr("Written: %1").arg(report.outputs.join(QStringLiteral(", ")))}).join(QStringLiteral("\n")));
}

bool TextWindow::mayClose()
{
    takePair();
    if (!hasUnsaved())
        return true;
    const auto answer = QMessageBox::question(this, tr("Texts"), tr("The questions are not saved. Save them?"), QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    return answer == QMessageBox::Discard || (answer == QMessageBox::Save && save());
}

void TextWindow::closeEvent(QCloseEvent *event)
{
    if (!mayClose()) {
        event->ignore();
        return;
    }
    if (m_run->isRunning())
        m_run->stop();
    QMainWindow::closeEvent(event);
}
