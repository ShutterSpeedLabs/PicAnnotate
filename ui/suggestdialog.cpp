#include "suggestdialog.h"

#include "serverchooser.h"
#include "theme.h"

#include "../ai/draftwriter.h"
#include "../ai/modelmanager.h"
#include "../core/project.h"
#include "../remote/remotecomputer.h"
#include "../remote/workplace.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

const QString kGroup = QStringLiteral("suggestLabels");
constexpr int kTrial = 10;
constexpr int kProposeFrom = 20;
constexpr int kNoPlace = -1;

} // namespace

SuggestDialog::SuggestDialog(Project &project, QWidget *parent)
    : QDialog(parent)
    , m_project(project)
    , m_about(new QLineEdit(this))
    , m_propose(new QPushButton(tr("Propose Classes"), this))
    , m_classes(new QListWidget(this))
    , m_scenes(new QListWidget(this))
    , m_objects(new QCheckBox(tr("Boxes around objects"), this))
    , m_outlines(new QCheckBox(tr("with their exact outlines"), this))
    , m_tracks(new QCheckBox(tr("followed through the video"), this))
    , m_words(new QCheckBox(tr("Words in the image, with their places"), this))
    , m_captions(new QCheckBox(tr("A caption"), this))
    , m_questions(new QCheckBox(tr("Questions with answers:"), this))
    , m_questionCount(new QSpinBox(this))
    , m_imageClasses(new QCheckBox(tr("Classes of the whole image"), this))
    , m_english(new QCheckBox(tr("English"), this))
    , m_hindi(new QCheckBox(tr("Hindi"), this))
    , m_finder(new QComboBox(this))
    , m_finderWhy(new QLabel(this))
    , m_score(new QDoubleSpinBox(this))
    , m_place(new QComboBox(this))
    , m_placeNote(new QLabel(this))
    , m_server(new ServerChooser(this))
    , m_onlyUnlabelled(new QCheckBox(tr("Leave out images that have labels already"), this))
    , m_try(new QPushButton(this))
    , m_all(new QPushButton(this))
    , m_pause(new QPushButton(tr("Pause"), this))
    , m_accept(new QPushButton(tr("Accept This Image"), this))
    , m_next(new QPushButton(tr("Next to Check"), this))
    , m_progress(new QProgressBar(this))
    , m_state(new QLabel(this))
{
    setObjectName(QStringLiteral("suggestDialog"));
    setWindowTitle(tr("Suggest Labels"));
    for (const auto &[widget, name] : {std::pair<QWidget *, const char *>{m_propose, "suggestPropose"}, {m_classes, "suggestClasses"}, {m_scenes, "suggestScenes"}, {m_try, "suggestTry"}, {m_all, "suggestAll"}, {m_place, "suggestPlace"}, {m_finder, "suggestFinder"}})
        widget->setObjectName(QLatin1String(name));
    auto *intro = new QLabel(tr("AI models look at your images and suggest labels. Everything stays a suggestion until you accept it."), this);
    intro->setWordWrap(true);
    m_about->setPlaceholderText(tr("For example: thermal images from a car, driving in a city"));
    m_propose->setToolTip(tr("The model that sees looks at %1 images and says what could be labelled on them").arg(kProposeFrom));
    m_questionCount->setRange(1, 10);
    m_score->setRange(0.05, 0.95);
    m_score->setSingleStep(0.05);
    m_score->setToolTip(tr("Lower finds more, and more that is wrong. The Predictions panel can hide unsure ones later."));
    for (QLabel *label : {m_finderWhy, m_placeNote, m_state})
        label->setWordWrap(true);
    for (QLabel *label : {m_finderWhy, m_placeNote})
        label->setStyleSheet(QStringLiteral("color: %1;").arg(Theme::Color::muted().name()));
    m_accept->setToolTip(tr("Boxes and texts of the image that is shown"));
    m_progress->setTextVisible(false);

    // ---- what is on the images
    auto *things = new QGroupBox(tr("1. What is on the images"), this);
    auto *thingsLayout = new QVBoxLayout(things);
    auto *aboutRow = new QHBoxLayout;
    aboutRow->addWidget(m_about, 1);
    aboutRow->addWidget(m_propose);
    thingsLayout->addLayout(aboutRow);
    auto *lists = new QHBoxLayout;
    const auto listed = [&](const QString &title, QListWidget *list) {
        auto *box = new QVBoxLayout;
        box->addWidget(new QLabel(title, this));
        list->setMinimumHeight(120);
        list->setSelectionMode(QAbstractItemView::ExtendedSelection);
        list->setToolTip(tr("Tick what is to be looked for. Double-click renames."));
        box->addWidget(list, 1);
        auto *row = new QHBoxLayout;
        auto *add = new QPushButton(tr("Add..."), this);
        auto *remove = new QPushButton(tr("Remove"), this);
        row->addWidget(add);
        row->addWidget(remove);
        row->addStretch(1);
        box->addLayout(row);
        connect(add, &QPushButton::clicked, this, [this, list] { askForClass(list); });
        connect(remove, &QPushButton::clicked, this, [this, list] {
            qDeleteAll(list->selectedItems());
            updateState();
        });
        connect(list, &QListWidget::itemChanged, this, [this] { updateState(); });
        lists->addLayout(box);
    };
    listed(tr("Objects:"), m_classes);
    listed(tr("Classes of whole images:"), m_scenes);
    thingsLayout->addLayout(lists);

    // ---- what to suggest
    auto *what = new QGroupBox(tr("2. What to suggest"), this);
    auto *whatLayout = new QVBoxLayout(what);
    auto *objectsRow = new QHBoxLayout;
    objectsRow->addWidget(m_objects);
    objectsRow->addWidget(m_outlines);
    objectsRow->addWidget(m_tracks);
    objectsRow->addStretch(1);
    whatLayout->addLayout(objectsRow);
    whatLayout->addWidget(m_words);
    auto *textRow = new QHBoxLayout;
    textRow->addWidget(m_captions);
    textRow->addSpacing(12);
    textRow->addWidget(m_questions);
    textRow->addWidget(m_questionCount);
    textRow->addSpacing(12);
    textRow->addWidget(new QLabel(tr("in"), this));
    textRow->addWidget(m_english);
    textRow->addWidget(m_hindi);
    textRow->addStretch(1);
    whatLayout->addLayout(textRow);
    whatLayout->addWidget(m_imageClasses);

    // ---- by what
    auto *models = new QGroupBox(tr("3. With what"), this);
    auto *form = new QFormLayout(models);
    auto *finderRow = new QHBoxLayout;
    finderRow->addWidget(m_finder, 1);
    finderRow->addWidget(new QLabel(tr("at least this sure:"), this));
    finderRow->addWidget(m_score);
    form->addRow(tr("Finds objects:"), finderRow);
    form->addRow(QString(), m_finderWhy);
    form->addRow(tr("On which computer:"), m_place);
    form->addRow(QString(), m_placeNote);
    form->addRow(tr("Writes and sees:"), m_server);

    auto *buttons = new QHBoxLayout;
    m_try->setDefault(true);
    buttons->addWidget(m_try);
    buttons->addWidget(m_all);
    buttons->addWidget(m_pause);
    buttons->addStretch(1);
    buttons->addWidget(m_accept);
    buttons->addWidget(m_next);
    auto *close = new QPushButton(tr("Close"), this);
    buttons->addWidget(close);
    for (QPushButton *button : {m_all, m_pause, m_accept, m_next, close, m_propose})
        button->setAutoDefault(false);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addWidget(things, 1);
    layout->addWidget(what);
    layout->addWidget(models);
    layout->addWidget(m_onlyUnlabelled);
    layout->addWidget(m_progress);
    layout->addWidget(m_state);
    layout->addLayout(buttons);
    const QSize room = (screen() ? screen() : QApplication::primaryScreen())->availableSize();
    resize(std::min(room.width() - 80, 720), std::min(room.height() - 90, 760));

    m_finder->addItem(tr("Detector"), int(SuggestRun::Finder::Detector));
    m_finder->addItem(tr("Finds what is written"), int(SuggestRun::Finder::ByText));
    m_finder->addItem(tr("The model that sees"), int(SuggestRun::Finder::Seeing));
    restore();

    for (QCheckBox *box : {m_objects, m_outlines, m_tracks, m_words, m_captions, m_questions, m_imageClasses, m_english, m_hindi, m_onlyUnlabelled})
        connect(box, &QCheckBox::toggled, this, &SuggestDialog::updateState);
    connect(m_finder, &QComboBox::activated, this, [this] {
        m_finderChosen = true;
        updateState();
    });
    connect(m_place, &QComboBox::activated, this, &SuggestDialog::updateState);
    connect(m_score, &QDoubleSpinBox::valueChanged, this, &SuggestDialog::updateState);
    connect(m_questionCount, &QSpinBox::valueChanged, this, &SuggestDialog::updateState);
    connect(m_about, &QLineEdit::textChanged, this, &SuggestDialog::updateState);
    connect(m_server, &ServerChooser::changed, this, &SuggestDialog::updateState);
    connect(m_propose, &QPushButton::clicked, this, [this] {
        const ChatServer::Settings settings = m_server->settings();
        if (ServerChooser::confirm(this, {{settings, m_server->model(), kProposeFrom}}))
            emit proposeRequested(settings, m_about->text().trimmed());
    });
    const auto begin = [this](const QList<int> &frames) {
        const SuggestRun::Plan now = plan();
        int sent = 0;
        sent += (now.captions || now.questions > 0) ? int(now.languages.size()) : 0;
        sent += now.imageClasses.isEmpty() ? 0 : 1;
        sent += now.objects && now.finder == SuggestRun::Finder::Seeing ? 1 : 0;
        if (sent > 0 && !ServerChooser::confirm(this, {{now.server, m_server->model(), sent * int(frames.size())}}))
            return;
        keep();
        emit runRequested(frames);
    };
    connect(m_try, &QPushButton::clicked, this, [this, begin] { begin(trialFrames()); });
    connect(m_all, &QPushButton::clicked, this, [this, begin] { begin(allFrames()); });
    connect(m_pause, &QPushButton::clicked, this, [this] {
        m_pause->setEnabled(false);
        say(tr("It pauses after what it is looking at..."));
        emit pauseRequested();
    });
    connect(m_accept, &QPushButton::clicked, this, &SuggestDialog::acceptImageRequested);
    connect(m_next, &QPushButton::clicked, this, &SuggestDialog::nextRequested);
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    connect(&WorkPlace::instance(), &WorkPlace::stateChanged, this, &SuggestDialog::updateState);
    setRunning(false);
    Theme::applyWindowChrome(this);
}

void SuggestDialog::restore()
{
    QSettings settings;
    settings.beginGroup(kGroup);
    const auto flag = [&](const char *key, bool otherwise) { return settings.value(QLatin1String(key), otherwise).toBool(); };
    m_objects->setChecked(flag("objects", true));
    m_outlines->setChecked(flag("outlines", false));
    m_tracks->setChecked(true);
    m_words->setChecked(flag("words", false));
    m_captions->setChecked(flag("captions", false));
    m_questions->setChecked(flag("questions", false));
    m_questionCount->setValue(settings.value(QStringLiteral("questionCount"), 3).toInt());
    m_imageClasses->setChecked(flag("imageClasses", false));
    m_english->setChecked(flag("english", true));
    m_hindi->setChecked(flag("hindi", false));
    m_onlyUnlabelled->setChecked(flag("onlyUnlabelled", true));
    m_score->setValue(settings.value(QStringLiteral("score"), 0.35).toDouble());
    m_about->setText(QSettings().value(QStringLiteral("drafts/about")).toString());
    m_server->setSettings(ChatServer::Settings::saved());
    // What the project knows already.
    for (const LabelClass &label : std::as_const(m_project).labelSchema().classes())
        addClass(m_classes, label.trainingName(), true);
    for (const LabelClass &label : std::as_const(m_project).imageClasses().schema.classes())
        addClass(m_scenes, label.trainingName(), true);
}

void SuggestDialog::keep() const
{
    QSettings settings;
    settings.beginGroup(kGroup);
    for (const auto &[key, box] : {std::pair{"objects", m_objects}, std::pair{"outlines", m_outlines}, std::pair{"words", m_words}, std::pair{"captions", m_captions}, std::pair{"questions", m_questions},
                                   std::pair{"imageClasses", m_imageClasses}, std::pair{"english", m_english}, std::pair{"hindi", m_hindi}, std::pair{"onlyUnlabelled", m_onlyUnlabelled}})
        settings.setValue(QLatin1String(key), box->isChecked());
    settings.setValue(QStringLiteral("questionCount"), m_questionCount->value());
    settings.setValue(QStringLiteral("score"), m_score->value());
    settings.endGroup();
    QSettings().setValue(QStringLiteral("drafts/about"), m_about->text());
    m_server->settings().save();
}

void SuggestDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    refresh();
}

void SuggestDialog::refresh()
{
    fillPlaces();
    updateState();
}

// Asked for every run: nothing is chosen at first when there is a choice.
void SuggestDialog::fillPlaces()
{
    const QString before = m_place->currentData().toString();
    const bool had = hasComputer() && m_place->count() > 0;
    m_place->clear();
    m_place->addItem(tr("This computer"), QStringLiteral("here"));
    for (const RemoteComputer &one : RemoteComputers::all()) {
        if (one.isSetUp())
            m_place->addItem(one.card.isEmpty() ? one.name : QStringLiteral("%1 (%2)").arg(one.name, one.card), one.id);
    }
    if (m_place->count() == 1) {
        m_place->setCurrentIndex(0);
        return;
    }
    m_place->setPlaceholderText(tr("Choose for this run"));
    m_place->setCurrentIndex(had ? m_place->findData(before) : kNoPlace);
}

bool SuggestDialog::hasComputer() const { return m_place->currentIndex() >= 0; }

QString SuggestDialog::computer() const
{
    const QString id = m_place->currentData().toString();
    return id == QLatin1String("here") ? QString() : id;
}

void SuggestDialog::addClass(QListWidget *list, const QString &name, bool on, int images, int of)
{
    const QString plain = name.simplified();
    if (plain.isEmpty())
        return;
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->text().compare(plain, Qt::CaseInsensitive) == 0) {
            if (images > 0)
                list->item(i)->setToolTip(tr("on %1 of %2 images").arg(images).arg(of));
            return;
        }
    }
    auto *item = new QListWidgetItem(plain, list);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable | Qt::ItemIsUserCheckable);
    item->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    if (images > 0)
        item->setToolTip(tr("on %1 of %2 images").arg(images).arg(of));
}

void SuggestDialog::askForClass(QListWidget *list)
{
    const QString text = QInputDialog::getText(this, tr("Add a Class"), list == m_classes ? tr("What to look for, such as \"helmet\". Several with commas:") : tr("What can be said of a whole image, such as \"night\". Several with commas:"));
    for (const QString &name : text.split(QLatin1Char(','), Qt::SkipEmptyParts))
        addClass(list, name, true);
    updateState();
}

QStringList SuggestDialog::ticked(const QListWidget *list) const
{
    QStringList names;
    for (int i = 0; i < list->count(); ++i) {
        const QString name = list->item(i)->text().simplified();
        if (list->item(i)->checkState() == Qt::Checked && !name.isEmpty() && !names.contains(name, Qt::CaseInsensitive))
            names << name;
    }
    return names;
}

void SuggestDialog::showProposal(const ClassProposer::Proposal &proposal)
{
    if (!proposal.error.isEmpty()) {
        say(proposal.error, true);
        return;
    }
    // Ticked is what is on a good part of the images; the rest is there to be chosen.
    const int often = std::max(1, proposal.images / 5);
    for (const ClassProposer::Class &one : proposal.objects)
        addClass(m_classes, one.name, one.images >= often, one.images, proposal.images);
    for (const ClassProposer::Class &one : proposal.scenes)
        addClass(m_scenes, one.name, one.images >= often, one.images, proposal.images);
    if (!proposal.scenes.isEmpty() && !m_imageClasses->isChecked())
        m_imageClasses->setToolTip(tr("Tick this to have the classes above given to the images"));
    say(tr("Proposed from %1 images. Untick, rename or add before you go on; the number of images is shown when the mouse rests on a class.").arg(proposal.images));
    updateState();
}

SuggestRun::Plan SuggestDialog::plan() const
{
    SuggestRun::Plan plan;
    plan.objects = m_objects->isChecked();
    plan.classes = plan.objects ? ticked(m_classes) : QStringList();
    plan.finder = SuggestRun::Finder(m_finder->currentData().toInt());
    plan.outlines = plan.objects && m_outlines->isEnabled() && m_outlines->isChecked();
    plan.tracks = plan.objects && m_tracks->isEnabled() && m_tracks->isChecked() && m_project.isVideoSource();
    plan.score = float(m_score->value());
    plan.words = m_words->isChecked();
    plan.captions = m_captions->isChecked();
    plan.questions = m_questions->isChecked() ? m_questionCount->value() : 0;
    plan.languages.clear();
    if (m_english->isChecked())
        plan.languages << QStringLiteral("en");
    if (m_hindi->isChecked())
        plan.languages << QStringLiteral("hi");
    if (m_imageClasses->isChecked())
        plan.imageClasses = ticked(m_scenes);
    plan.onlyOneClass = std::as_const(m_project).imageClasses().onlyOne && !std::as_const(m_project).imageClasses().schema.classes().isEmpty();
    plan.about = m_about->text().trimmed();
    plan.server = m_server->settings();
    return plan;
}

QList<int> SuggestDialog::allFrames() const
{
    const Project &project = m_project;
    const bool tracks = plan().tracks;
    QList<int> frames;
    for (int frame = 0; frame < project.frameCount(); ++frame) {
        const FrameAnnotations &one = project.annotationsAt(frame);
        // A track runs through frames, whatever is on them already.
        if (!tracks && (one.isLeftOut() || m_finished.contains(frame) || (m_onlyUnlabelled->isChecked() && one.hasContent())))
            continue;
        frames << frame;
    }
    return frames;
}

QList<int> SuggestDialog::trialFrames() const
{
    const QList<int> all = allFrames();
    if (plan().tracks) {
        // Two seconds from here on.
        const int count = std::max(20, int(std::lround(2.0 * std::max(1.0, m_project.frameRate()))));
        const int from = std::clamp(m_project.currentIndex(), 0, std::max(0, int(all.size()) - count));
        return all.mid(from, count);
    }
    if (all.size() <= kTrial)
        return all;
    QList<int> some;
    for (int i = 0; i < kTrial; ++i)
        some << all.at(qsizetype((2 * qint64(i) + 1) * all.size() / (2 * kTrial)));
    return some;
}

void SuggestDialog::updateState()
{
    const QStringList classes = ticked(m_classes);
    const SuggestRun::Advice advice = SuggestRun::adviceFor(classes);
    if (!m_finderChosen && !classes.isEmpty())
        m_finder->setCurrentIndex(m_finder->findData(int(advice.finder)));
    const auto finder = SuggestRun::Finder(m_finder->currentData().toInt());
    const ModelManager &manager = ModelManager::instance();
    const ModelTask task = finder == SuggestRun::Finder::ByText ? ModelTask::TextDetection : ModelTask::Detection;
    QString why;
    if (finder != SuggestRun::Finder::Seeing && !manager.isUsable(manager.selectedModelId(task), &why))
        why = tr("%1 AI > Model Manager has it.").arg(why);
    else if (classes.isEmpty())
        why = tr("With classes above, PicAnnotate suggests which way suits them.");
    else if (finder == advice.finder)
        why = advice.why;
    else if (finder == SuggestRun::Finder::Detector)
        why = tr("The detector leaves out classes that it does not know.");
    if (const ModelSpec *spec = finder == SuggestRun::Finder::Seeing ? nullptr : manager.registry().model(manager.selectedModelId(task)))
        why = spec->displayName + QStringLiteral(": ") + why;
    m_finderWhy->setText(why);

    const bool video = m_project.isVideoSource();
    m_tracks->setVisible(video);
    m_tracks->setEnabled(m_objects->isChecked() && finder != SuggestRun::Finder::Seeing);
    const bool tracks = video && m_tracks->isEnabled() && m_tracks->isChecked();
    m_outlines->setEnabled(m_objects->isChecked() && finder != SuggestRun::Finder::Seeing && !tracks);
    m_outlines->setToolTip(tr("SAM traces what is found. Not together with tracks, and not for boxes of the model that sees."));
    m_questionCount->setEnabled(m_questions->isChecked());
    m_english->setEnabled(m_captions->isChecked() || m_questions->isChecked());
    m_hindi->setEnabled(m_english->isEnabled());
    m_onlyUnlabelled->setEnabled(!tracks);

    const SuggestRun::Plan now = plan();
    // What was tried counts only for the same plan.
    const QString key = QStringList{QString::number(now.objects), QString::number(int(now.finder)), now.classes.join(QLatin1Char(',')), QString::number(double(now.score)), QString::number(now.outlines), QString::number(now.tracks), QString::number(now.words),
                                    QString::number(now.captions), QString::number(now.questions), now.languages.join(QLatin1Char(',')), now.imageClasses.join(QLatin1Char(',')), now.server.model, now.about}.join(QLatin1Char('|'));
    if (key != m_triedPlan && !m_running) {
        m_triedPlan = key;
        m_tried = false;
        m_finished.clear();
    }

    // The card there may be full with a language model.
    QString place;
    if (!hasComputer()) {
        place = tr("Boxes, outlines and words are found there. It is asked for every run.");
    } else if (!computer().isEmpty() && computer() == WorkPlace::computerId()) {
        const QJsonObject about = WorkPlace::about();
        const double used = about[QStringLiteral("memory_used_gb")].toDouble(), all = about[QStringLiteral("memory_gb")].toDouble();
        if (all > 0.0 && used > 0.8 * all)
            place = tr("Its graphics card is nearly full: %1 of %2 GB. Finding objects can be slow there, or fail, as long as another program uses it.").arg(used, 0, 'f', 1).arg(all, 0, 'f', 0);
    }
    m_placeNote->setText(place);
    m_placeNote->setVisible(!place.isEmpty());

    QString missing;
    if (now.isEmpty() && !m_imageClasses->isChecked())
        missing = tr("Tick what is to be suggested.");
    else if (now.objects && now.classes.isEmpty())
        missing = tr("Say which objects to look for: propose or add classes.");
    else if (m_imageClasses->isChecked() && now.imageClasses.isEmpty())
        missing = tr("Add classes of whole images, or untick them.");
    else if ((now.captions || now.questions > 0) && now.languages.isEmpty())
        missing = tr("Tick a language.");
    else if (now.needsServer() && !m_server->isReady())
        missing = tr("Choose the model that writes and sees.");
    else if (!hasComputer())
        missing = tr("Choose the computer for this run.");
    const int all = int(allFrames().size());
    const int few = int(trialFrames().size());
    m_try->setText(tracks ? tr("Try Two Seconds") : tr("Try %n Image(s)", nullptr, few));
    m_all->setText(m_tried && !tracks ? tr("The Other %1").arg(all) : tracks ? tr("The Whole Video") : tr("All %1").arg(all));
    m_try->setEnabled(!m_running && missing.isEmpty() && few > 0);
    m_all->setEnabled(!m_running && missing.isEmpty() && all > 0);
    m_propose->setEnabled(!m_running && m_server->isReady() && m_project.frameCount() > 0);
    if (!m_running)
        m_try->setToolTip(missing);
    m_all->setToolTip(!missing.isEmpty() ? missing : m_tried ? QString() : tr("Try a few first: what is wrong shows there, and not after a night."));
}

void SuggestDialog::setRunning(bool running, bool proposing)
{
    m_running = running;
    m_progress->setVisible(running);
    if (running)
        m_progress->setRange(0, 0);
    m_pause->setVisible(running);
    m_pause->setEnabled(running);
    m_pause->setText(proposing ? tr("Stop") : tr("Pause"));
    for (QWidget *widget : {static_cast<QWidget *>(m_classes), static_cast<QWidget *>(m_scenes), static_cast<QWidget *>(m_about), static_cast<QWidget *>(m_place), static_cast<QWidget *>(m_server), static_cast<QWidget *>(m_finder)})
        widget->setEnabled(!running);
    m_accept->setEnabled(!running);
    m_next->setEnabled(!running);
    updateState();
}

void SuggestDialog::showProgress(const QString &what, int done, int total)
{
    m_progress->setRange(0, total);
    m_progress->setValue(done);
    if (m_pause->isEnabled())
        say(tr("%1: image %2 of %3").arg(what).arg(std::min(done + 1, total)).arg(total));
}

void SuggestDialog::noteFinished(const QList<int> &frames)
{
    for (int frame : frames)
        m_finished.insert(frame);
    m_tried = m_tried || !frames.isEmpty();
}

void SuggestDialog::showSummary(const SuggestRun::Summary &summary, int left)
{
    QStringList got;
    if (summary.objects > 0)
        got << tr("%n object(s)", nullptr, summary.objects);
    if (summary.tracks > 0)
        got << tr("%n track(s)", nullptr, summary.tracks);
    if (summary.texts > 0)
        got << tr("%n text(s)", nullptr, summary.texts);
    if (summary.classified > 0)
        got << tr("classes for %n image(s)", nullptr, summary.classified);
    QString text = !summary.error.isEmpty() ? tr("It ended early: %1 ").arg(summary.error) : summary.paused ? tr("Paused, with %n image(s) left. ", nullptr, left) : QString();
    text += got.isEmpty() ? tr("Nothing was found on %n image(s).", nullptr, summary.images) : tr("On %n image(s): ", nullptr, summary.images) + got.join(QStringLiteral(", ")) + QLatin1Char('.');
    if (!got.isEmpty())
        text += QLatin1Char(' ') + tr("Look through them with Next to Check. When something is wrong, change it above and try again.");
    if (!summary.problems.isEmpty())
        text += QLatin1Char(' ') + summary.problems.mid(0, 3).join(QStringLiteral("; ")) + QLatin1Char('.');
    say(text, !summary.error.isEmpty());
    // Asked for every run.
    if (m_place->count() > 1 && !summary.paused)
        m_place->setCurrentIndex(kNoPlace);
    updateState();
}

void SuggestDialog::say(const QString &text, bool isProblem)
{
    m_state->setStyleSheet(isProblem ? QStringLiteral("color: #f0b95a;") : QString());
    m_state->setText(text);
}
