#include "draftsdialog.h"

#include "theme.h"

#include "../core/project.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QShowEvent>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

namespace {

const QString kGroup = QStringLiteral("drafts");
constexpr int kNewClass = -2;   // in the list of classes: a class "text", made when it is needed

QString durationText(double seconds)
{
    if (seconds < 90)
        return QObject::tr("about %n second(s) left", nullptr, std::max(1, int(seconds)));
    if (seconds < 5400)
        return QObject::tr("about %n minute(s) left", nullptr, int(seconds / 60 + 0.5));
    return QObject::tr("about %1 hours left").arg(seconds / 3600.0, 0, 'f', 1);
}

} // namespace

DraftsDialog::DraftsDialog(Project *project, DraftWriter *writer, QWidget *parent)
    : QDialog(parent)
    , m_project(project)
    , m_writer(writer)
    , m_server(new ChatServer(this))
    , m_captions(new QCheckBox(tr("A caption"), this))
    , m_questions(new QCheckBox(tr("Questions with answers:"), this))
    , m_questionCount(new QSpinBox(this))
    , m_phrases(new QCheckBox(tr("A phrase for each shape that has none"), this))
    , m_words(new QCheckBox(tr("The text in the image, read by"), this))
    , m_wordsBy(new QComboBox(this))
    , m_wordShapes(new QCheckBox(tr("Also a shape around each line, of class"), this))
    , m_wordClass(new QComboBox(this))
    , m_english(new QCheckBox(tr("English"), this))
    , m_hindi(new QCheckBox(tr("Hindi"), this))
    , m_about(new QLineEdit(this))
    , m_useLabels(new QCheckBox(tr("Tell the model what is labelled in the image"), this))
    , m_serverBox(new QGroupBox(tr("AI model"), this))
    , m_url(new QLineEdit(this))
    , m_connect(new QPushButton(tr("Connect"), this))
    , m_model(new QComboBox(this))
    , m_atOnce(new QSpinBox(this))
    , m_serverState(new QLabel(this))
    , m_thisImage(new QRadioButton(tr("This image"), this))
    , m_allImages(new QRadioButton(this))
    , m_onlyMissing(new QCheckBox(tr("Leave out what an image has already"), this))
    , m_progress(new QProgressBar(this))
    , m_state(new QLabel(this))
    , m_problems(new QPlainTextEdit(this))
    , m_start(new QPushButton(tr("Write Drafts"), this))
    , m_stop(new QPushButton(tr("Stop"), this))
    , m_next(new QPushButton(tr("Next Draft"), this))
{
    setWindowTitle(tr("Write Drafts with AI"));

    auto *intro = new QLabel(tr("An AI model on your own computer or network writes first versions. They stay marked as "
                                "drafts, and out of training sets, until you accept or correct them in the Text panel."),
                             this);
    intro->setWordWrap(true);

    m_questionCount->setRange(1, 10);
    m_questionCount->setSuffix(tr(" per image"));
    m_wordsBy->addItem(tr("the built-in reader (Hindi, English)"), int(DraftWriter::Words::Reader));
    m_wordsBy->addItem(tr("the AI model"), int(DraftWriter::Words::Model));
    m_wordsBy->setToolTip(tr("The built-in reader is quick, needs no server and also gives the place of each line. A "
                             "large AI model reads handwriting and other scripts better."));
    m_phrases->setToolTip(tr("Such as \"the red car on the left\": what fits this object and no other in the image. "
                             "Shapes of tracks are left out. Written in the first language chosen."));
    m_about->setPlaceholderText(tr("For example: thermal images from a car, driving in a city"));
    m_about->setToolTip(tr("What the model cannot see from one image. It is told this with every image."));
    m_useLabels->setToolTip(tr("Classes, numbers and places of the shapes, so that the texts agree with the labels"));
    m_url->setToolTip(tr("Ollama: http://localhost:11434/v1. LM Studio: http://localhost:1234/v1. llama.cpp: "
                         "http://localhost:8080/v1. Images are only sent to this computer or your own network."));
    m_model->setEditable(true);
    m_model->setInsertPolicy(QComboBox::NoInsert);
    m_model->setMinimumWidth(260);
    m_model->setToolTip(tr("It must be a model that sees images, such as Qwen3-VL, Qwen3.5 or Gemma 4"));
    m_atOnce->setRange(1, 32);
    m_atOnce->setToolTip(tr("More is faster on a large graphics card, when the server takes several at once "
                            "(Ollama: OLLAMA_NUM_PARALLEL)"));
    m_serverState->setWordWrap(true);
    m_problems->setReadOnly(true);
    m_problems->setMaximumHeight(90);
    m_problems->hide();
    m_state->setWordWrap(true);
    m_progress->hide();
    m_stop->setEnabled(false);
    m_start->setDefault(true);
    m_start->setMinimumWidth(130);   // the default button is bold, which its width does not count in

    const auto row = [this](std::initializer_list<QWidget *> widgets) {
        auto *layout = new QHBoxLayout;
        for (QWidget *widget : widgets)
            layout->addWidget(widget);
        layout->addStretch();
        return layout;
    };

    auto *what = new QGroupBox(tr("What to write"), this);
    auto *whatLayout = new QVBoxLayout(what);
    whatLayout->addWidget(m_captions);
    whatLayout->addLayout(row({m_questions, m_questionCount}));
    whatLayout->addWidget(m_phrases);
    whatLayout->addLayout(row({m_words, m_wordsBy}));
    auto *shapes = row({m_wordShapes, m_wordClass});
    shapes->setContentsMargins(22, 0, 0, 0);
    whatLayout->addLayout(shapes);

    auto *how = new QGroupBox(tr("How"), this);
    auto *howLayout = new QFormLayout(how);
    howLayout->addRow(tr("Languages:"), row({m_english, m_hindi}));
    howLayout->addRow(tr("About the images:"), m_about);
    howLayout->addRow(QString(), m_useLabels);

    auto *serverLayout = new QFormLayout(m_serverBox);
    auto *urlRow = new QHBoxLayout;
    urlRow->addWidget(m_url, 1);
    urlRow->addWidget(m_connect);
    serverLayout->addRow(tr("Server:"), urlRow);
    serverLayout->addRow(tr("Model:"), m_model);
    serverLayout->addRow(tr("Images at once:"), row({m_atOnce}));
    serverLayout->addRow(m_serverState);

    auto *which = new QGroupBox(tr("For which images"), this);
    auto *whichLayout = new QVBoxLayout(which);
    whichLayout->addLayout(row({m_thisImage, m_allImages}));
    whichLayout->addWidget(m_onlyMissing);

    auto *close = new QPushButton(tr("Close"), this);
    close->setAutoDefault(false);
    m_connect->setAutoDefault(false);
    m_stop->setAutoDefault(false);
    m_next->setAutoDefault(false);
    m_next->setToolTip(tr("Go to the next image with a draft to check"));
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_next);
    buttons->addStretch();
    buttons->addWidget(m_start);
    buttons->addWidget(m_stop);
    buttons->addWidget(close);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addWidget(what);
    layout->addWidget(how);
    layout->addWidget(m_serverBox);
    layout->addWidget(which);
    layout->addWidget(m_progress);
    layout->addWidget(m_state);
    layout->addWidget(m_problems);
    layout->addStretch();
    layout->addLayout(buttons);
    resize(520, sizeHint().height());

    restoreChoices();

    for (QCheckBox *box : {m_captions, m_questions, m_phrases, m_words, m_wordShapes, m_english, m_hindi})
        connect(box, &QCheckBox::toggled, this, &DraftsDialog::updateEnabled);
    connect(m_wordsBy, &QComboBox::currentIndexChanged, this, &DraftsDialog::updateEnabled);
    connect(m_model, &QComboBox::currentTextChanged, this, &DraftsDialog::updateEnabled);
    connect(m_connect, &QPushButton::clicked, this, &DraftsDialog::updateModels);
    connect(m_url, &QLineEdit::returnPressed, this, &DraftsDialog::updateModels);
    connect(m_start, &QPushButton::clicked, this, &DraftsDialog::start);
    connect(m_stop, &QPushButton::clicked, m_writer, &DraftWriter::stop);
    connect(m_next, &QPushButton::clicked, this, &DraftsDialog::nextDraftRequested);
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    connect(m_writer, &DraftWriter::progress, this, &DraftsDialog::showProgress);
    connect(m_writer, &DraftWriter::finished, this, &DraftsDialog::showFinished);

    refresh();
    if (m_writer->isRunning())
        showProgress();
    Theme::applyWindowChrome(this);
}

// Texts that wrap need more height than Qt gives a new window, and take it from the
// fields, which then cut off what is in them.
void DraftsDialog::fitHeight()
{
    layout()->activate();
    const int wide = std::max(width(), layout()->totalMinimumSize().width());
    resize(wide, std::max(height(), layout()->hasHeightForWidth() ? layout()->totalHeightForWidth(wide) : sizeHint().height()));
}

void DraftsDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    refresh();
    fitHeight();
    // What models there are is asked for once by itself, when it is shown.
    if (!m_askedForModels && m_serverBox->isEnabled())
        QTimer::singleShot(0, this, &DraftsDialog::updateModels);
}

void DraftsDialog::refresh()
{
    m_allImages->setText(tr("All %n image(s)", nullptr, m_project->frameCount()));
    const QString before = m_wordClass->currentText();   // by name: another project gives the numbers to other classes
    m_wordClass->clear();
    for (const LabelClass &label : m_project->labelSchema().classes()) {
        if (label.allows(ShapeType::Polygon) || label.allows(ShapeType::Rect))
            m_wordClass->addItem(label.name, label.id);
    }
    // Never another class by itself: text boxes called "person" would spoil a dataset.
    int index = m_wordClass->findText(QStringLiteral("text"), Qt::MatchFixedString);
    if (index < 0)
        index = m_wordClass->findText(QStringLiteral("text"), Qt::MatchStartsWith);
    if (index < 0) {
        m_wordClass->insertItem(0, tr("text (new)"), kNewClass);
        index = 0;
    }
    if (const int same = m_wordClass->findText(before, Qt::MatchExactly); !before.isEmpty() && same >= 0)
        index = same;
    m_wordClass->setCurrentIndex(index);
    updateEnabled();
}

void DraftsDialog::restoreChoices()
{
    QSettings settings;
    settings.beginGroup(kGroup);
    const auto flag = [&settings](const char *key, bool otherwise) {
        return settings.value(QLatin1String(key), otherwise).toBool();
    };
    m_captions->setChecked(flag("captions", true));
    m_questions->setChecked(flag("questions", true));
    m_questionCount->setValue(settings.value(QStringLiteral("questionCount"), 3).toInt());
    m_phrases->setChecked(flag("phrases", false));
    m_words->setChecked(flag("words", false));
    m_wordsBy->setCurrentIndex(flag("wordsByModel", false) ? 1 : 0);
    m_wordShapes->setChecked(flag("wordShapes", false));
    m_english->setChecked(flag("english", true));
    m_hindi->setChecked(flag("hindi", false));
    m_about->setText(settings.value(QStringLiteral("about")).toString());
    m_useLabels->setChecked(flag("useLabels", true));
    m_onlyMissing->setChecked(flag("onlyMissing", true));
    m_thisImage->setChecked(true);   // all images only when asked for each time

    const ChatServer::Settings server = ChatServer::Settings::saved();
    m_url->setText(server.url);
    m_model->setCurrentText(server.model);
    m_atOnce->setValue(server.atOnce);
}

void DraftsDialog::saveChoices() const
{
    QSettings settings;
    settings.beginGroup(kGroup);
    settings.setValue(QStringLiteral("captions"), m_captions->isChecked());
    settings.setValue(QStringLiteral("questions"), m_questions->isChecked());
    settings.setValue(QStringLiteral("questionCount"), m_questionCount->value());
    settings.setValue(QStringLiteral("phrases"), m_phrases->isChecked());
    settings.setValue(QStringLiteral("words"), m_words->isChecked());
    settings.setValue(QStringLiteral("wordsByModel"), m_wordsBy->currentIndex() == 1);
    settings.setValue(QStringLiteral("wordShapes"), m_wordShapes->isChecked());
    settings.setValue(QStringLiteral("english"), m_english->isChecked());
    settings.setValue(QStringLiteral("hindi"), m_hindi->isChecked());
    settings.setValue(QStringLiteral("about"), m_about->text());
    settings.setValue(QStringLiteral("useLabels"), m_useLabels->isChecked());
    settings.setValue(QStringLiteral("onlyMissing"), m_onlyMissing->isChecked());
    settings.endGroup();
    server().save();
}

DraftWriter::Options DraftsDialog::options() const
{
    DraftWriter::Options options;
    options.captions = m_captions->isChecked();
    options.questions = m_questions->isChecked() ? m_questionCount->value() : 0;
    options.phrases = m_phrases->isChecked();
    options.words = m_words->isChecked() ? static_cast<DraftWriter::Words>(m_wordsBy->currentData().toInt())
                                         : DraftWriter::Words::None;
    options.wordShapes = options.words == DraftWriter::Words::Reader && m_wordShapes->isChecked();
    options.wordClass = options.wordShapes && m_wordClass->currentIndex() >= 0 ? m_wordClass->currentData().toInt() : -1;
    options.languages.clear();
    if (m_english->isChecked())
        options.languages << QStringLiteral("en");
    if (m_hindi->isChecked())
        options.languages << QStringLiteral("hi");
    options.about = m_about->text().trimmed();
    options.useLabels = m_useLabels->isChecked();
    options.onlyMissing = m_onlyMissing->isChecked();
    return options;
}

ChatServer::Settings DraftsDialog::server() const
{
    ChatServer::Settings settings = ChatServer::Settings::saved();
    settings.url = m_url->text().trimmed();
    settings.model = m_model->currentText().trimmed();
    settings.atOnce = m_atOnce->value();
    return settings;
}

QList<int> DraftsDialog::frames() const
{
    QList<int> frames;
    if (m_thisImage->isChecked()) {
        if (m_project->currentIndex() >= 0)
            frames << m_project->currentIndex();
    } else {
        for (int f = 0; f < m_project->frameCount(); ++f)
            frames << f;
    }
    return frames;
}

void DraftsDialog::updateEnabled()
{
    const bool running = m_writer->isRunning();
    const DraftWriter::Options chosen = options();
    const bool written = chosen.captions || chosen.questions > 0 || chosen.phrases;
    m_questionCount->setEnabled(m_questions->isChecked());
    m_wordsBy->setEnabled(m_words->isChecked());
    const bool byReader = chosen.words == DraftWriter::Words::Reader;
    m_wordShapes->setEnabled(byReader && m_wordClass->count() > 0);
    m_wordClass->setEnabled(m_wordShapes->isEnabled() && m_wordShapes->isChecked());
    m_english->setEnabled(written);
    m_hindi->setEnabled(written);
    m_about->setEnabled(chosen.needsServer());
    m_useLabels->setEnabled(chosen.captions || chosen.questions > 0);
    m_serverBox->setEnabled(chosen.needsServer());

    QString why;
    if (chosen.isEmpty())
        why = tr("Tick what is to be written.");
    else if (written && chosen.languages.isEmpty())
        why = tr("Tick a language.");
    else if (chosen.needsServer() && server().model.isEmpty())
        why = tr("Connect to the server and choose a model.");
    else if (byReader && !DraftWriter::readerReady(&why) && why.isEmpty())
        why = tr("The text reader is not available.");
    else if (m_project->frameCount() == 0)
        why = tr("Open some images first.");
    m_start->setEnabled(!running && why.isEmpty());
    m_start->setToolTip(why);
    m_stop->setEnabled(running);
    if (!running && !why.isEmpty())
        m_state->setText(why);
    else if (!running && m_writer->total() == 0)
        m_state->clear();
}

void DraftsDialog::updateModels()
{
    m_askedForModels = true;
    m_connect->setEnabled(false);
    m_serverState->setStyleSheet(QString());
    m_serverState->setText(tr("Asking the server ..."));
    m_server->listModels(server(), [this](const QStringList &models, const QString &error) {
        m_connect->setEnabled(true);
        const QString chosen = m_model->currentText();
        m_model->clear();
        m_model->addItems(models);
        if (!chosen.isEmpty())
            m_model->setCurrentText(chosen);
        if (!error.isEmpty()) {
            m_serverState->setStyleSheet(QStringLiteral("color: #f0b95a;"));
            m_serverState->setText(error);
        } else if (!chosen.isEmpty() && !models.contains(chosen)) {
            m_serverState->setStyleSheet(QStringLiteral("color: #f0b95a;"));
            m_serverState->setText(tr("The server has no model called %1 now. Choose one from the list.").arg(chosen));
        } else {
            m_serverState->setText(tr("Connected. %n model(s).", nullptr, int(models.size())));
        }
        updateEnabled();
    });
}

void DraftsDialog::start()
{
    emit aboutToStart();
    saveChoices();
    m_problems->hide();
    m_problems->clear();
    if (options().wordShapes && options().wordClass == kNewClass) {
        const int added = m_project->labelSchema().ensureClass(QStringLiteral("text"));
        emit classAdded();
        refresh();
        m_wordClass->setCurrentIndex(m_wordClass->findData(added));
    }
    QString error;
    if (!m_writer->start(frames(), options(), server(), &error)) {
        m_state->setText(error);
        return;
    }
    updateEnabled();
}

void DraftsDialog::showProgress()
{
    if (!m_writer->isRunning())
        return;
    m_progress->setVisible(true);
    m_progress->setRange(0, std::max(1, m_writer->total()));
    m_progress->setValue(m_writer->done());
    const DraftWriter::Summary &so = m_writer->summary();
    QString text = tr("Image %1 of %2").arg(m_writer->done()).arg(m_writer->total());
    if (so.texts + so.phrases > 0)
        text += tr(", %n draft(s) so far", nullptr, so.texts + so.phrases);
    const double left = m_writer->secondsLeft();
    if (left >= 0 && m_writer->done() < m_writer->total())
        text += QStringLiteral(", ") + durationText(left);
    m_state->setText(m_writer->done() == 0 ? tr("Working. The first image takes longer, while the model is loaded.")
                                           : text + QLatin1Char('.'));
    updateEnabled();
}

void DraftsDialog::showFinished()
{
    const DraftWriter::Summary &summary = m_writer->summary();
    m_progress->hide();
    QStringList written;
    if (summary.texts > 0)
        written << tr("%n text(s)", nullptr, summary.texts);
    if (summary.phrases > 0)
        written << tr("%n phrase(s) for shapes", nullptr, summary.phrases);
    if (summary.shapes > 0)
        written << tr("%n shape(s) around text", nullptr, summary.shapes);
    QString text = !summary.error.isEmpty() ? summary.error + QLatin1Char(' ')
                   : summary.stopped        ? tr("Stopped. ")
                                            : QString();
    text += written.isEmpty() ? tr("%n image(s) looked at, nothing new to write.", nullptr, summary.frames)
                              : tr("Written: %1. %2 of %3 images done. Check the drafts in the Text panel.")
                                    .arg(written.join(QStringLiteral(", "))).arg(summary.frames).arg(m_writer->total());
    m_state->setText(text);
    if (!summary.problems.isEmpty() && summary.error.isEmpty()) {
        m_problems->setPlainText(tr("%n image(s) where something was left out:", nullptr, summary.failed) + QLatin1Char('\n')
                                 + summary.problems.join(QLatin1Char('\n')));
        m_problems->show();
        fitHeight();
    }
    updateEnabled();
}
