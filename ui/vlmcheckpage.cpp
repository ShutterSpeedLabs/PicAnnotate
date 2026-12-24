#include "vlmcheckpage.h"

#include "findingsview.h"
#include "serverchooser.h"

#include "../core/project.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>

namespace {

enum Which { All, Sample, Searched, Flagged };
constexpr int kTrial = 30;

QString duration(double seconds)
{
    if (seconds < 90)
        return VlmCheckPage::tr("%1 s").arg(std::lround(seconds));
    if (seconds < 5400)
        return VlmCheckPage::tr("%1 min").arg(std::lround(seconds / 60));
    return VlmCheckPage::tr("%1 h").arg(seconds / 3600, 0, 'f', 1);
}

// Every so many, over the whole dataset: the first thirty are often of one scene.
QList<int> spread(const QList<int> &frames, int count)
{
    if (frames.size() <= count)
        return frames;
    QList<int> some;
    for (int i = 0; i < count; ++i)
        some.append(frames.at(int(qint64(i) * frames.size() / count)));
    return some;
}

ChatServer::Settings secondSaved(bool *used)
{
    QSettings settings;
    ChatServer::Settings second = ChatServer::Settings::saved();
    second.service = settings.value(QStringLiteral("ai/vlmCheck/secondService"), settings.contains(QStringLiteral("ai/vlmCheck/secondUrl")) ? QString() : second.service).toString();
    second.url = settings.value(QStringLiteral("ai/vlmCheck/secondUrl"), second.url).toString();
    second.model = settings.value(QStringLiteral("ai/vlmCheck/secondModel")).toString();
    *used = settings.value(QStringLiteral("ai/vlmCheck/useSecond"), false).toBool();
    return second;
}

} // namespace

VlmCheckPage::VlmCheckPage(const Project &project, VlmCheckRun *run, Thumbnails *thumbnails, const Frames &searched, const Frames &flagged,
                           QWidget *parent)
    : QWidget(parent)
    , m_project(project)
    , m_run(run)
    , m_searched(searched)
    , m_flagged(flagged)
    , m_fold(new QToolButton(this))
    , m_setup(new QWidget(this))
    , m_labels(new QCheckBox(tr("Classes and boxes"), this))
    , m_missing(new QCheckBox(tr("Objects without a label"), this))
    , m_images(new QCheckBox(tr("Images"), this))
    , m_texts(new QCheckBox(tr("Texts"), this))
    , m_about(new QLineEdit(this))
    , m_own(new QTableWidget(0, 4, this))
    , m_first(new ServerChooser(this))
    , m_useSecond(new QCheckBox(tr("Doubtful cases to:"), this))
    , m_second(new ServerChooser(this))
    , m_which(new QComboBox(this))
    , m_sample(new QSpinBox(this))
    , m_try(new QPushButton(tr("Try on %1 Images").arg(kTrial), this))
    , m_all(new QPushButton(tr("Check"), this))
    , m_stop(new QPushButton(tr("Stop"), this))
    , m_progress(new QProgressBar(this))
    , m_state(new QLabel(this))
    , m_view(new FindingsView(project, thumbnails, this))
{
    const VlmCheck::Options saved = VlmCheck::Options::saved();
    m_labels->setObjectName(QStringLiteral("vlmLabels"));
    m_missing->setObjectName(QStringLiteral("vlmMissing"));
    m_images->setObjectName(QStringLiteral("vlmImages"));
    m_texts->setObjectName(QStringLiteral("vlmTexts"));
    m_about->setObjectName(QStringLiteral("vlmAbout"));
    m_own->setObjectName(QStringLiteral("vlmOwn"));
    m_try->setObjectName(QStringLiteral("vlmTry"));
    m_all->setObjectName(QStringLiteral("vlmAll"));
    m_stop->setObjectName(QStringLiteral("vlmStop"));
    m_which->setObjectName(QStringLiteral("vlmWhich"));
    m_useSecond->setObjectName(QStringLiteral("vlmUseSecond"));
    m_first->setObjectName(QStringLiteral("vlmFirst"));
    m_second->setObjectName(QStringLiteral("vlmSecond"));
    m_labels->setChecked(saved.labels);
    m_missing->setChecked(saved.missing);
    m_images->setChecked(saved.images);
    m_texts->setChecked(saved.texts);
    m_labels->setToolTip(tr("Every object is shown to the model enlarged: is it really what its label says, and does the box fit?"));
    m_missing->setToolTip(tr("Only on images that are marked as done or boxes complete: elsewhere a missing box is no mistake."));
    m_images->setToolTip(tr("Usable or not: blurred, covered, a drawing, a screenshot, or not what the dataset is about"));
    m_texts->setToolTip(tr("Whether captions are true and answers right"));
    m_about->setText(saved.about);
    m_about->setPlaceholderText(tr("what the images show, in English, e.g.: thermal images of drones in the sky, taken from the ground"));
    m_own->setHorizontalHeaderLabels({tr("Your own question, answered with yes or no"), tr("A finding when"), tr("About"), QString()});
    m_own->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_own->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_own->verticalHeader()->hide();
    m_own->setMaximumHeight(120);
    m_own->setSelectionMode(QAbstractItemView::NoSelection);
    for (const VlmCheck::OwnQuestion &own : saved.own)
        addOwn(own);
    auto *add = new QPushButton(tr("Add a Question"), this);
    add->setObjectName(QStringLiteral("vlmAddOwn"));

    m_first->setSettings(ChatServer::Settings::saved());
    bool second = false;
    m_second->setSettings(secondSaved(&second));
    m_useSecond->setChecked(second);
    m_useSecond->setToolTip(tr("A small, fast model looks at everything. A stronger one looks only at what the first objects to or is not sure of, "
                               "and is not told what the first said."));
    m_second->setEnabled(second);

    m_which->addItem(tr("All images"), All);
    m_which->addItem(tr("A sample of"), Sample);
    m_which->addItem(tr("What the search found"), Searched);
    m_which->addItem(tr("What the measuring check found"), Flagged);
    m_sample->setRange(10, 100000);
    m_sample->setValue(300);
    m_sample->setSuffix(tr(" images"));
    m_sample->hide();

    auto *checks = new QHBoxLayout;
    for (QCheckBox *box : {m_labels, m_missing, m_images, m_texts})
        checks->addWidget(box);
    checks->addStretch();
    checks->addWidget(add);
    auto *form = new QFormLayout(m_setup);
    form->setContentsMargins(0, 0, 0, 0);
    form->addRow(tr("Check:"), checks);
    form->addRow(tr("About:"), m_about);
    form->addRow(m_own);
    form->addRow(tr("Looks at all:"), m_first);
    form->addRow(m_useSecond, m_second);

    auto *row = new QHBoxLayout;
    m_fold->setArrowType(Qt::DownArrow);
    m_fold->setAutoRaise(true);
    m_fold->setToolTip(tr("Show or hide what is asked"));
    row->addWidget(m_fold);
    row->addWidget(m_which);
    row->addWidget(m_sample);
    row->addWidget(m_try);
    row->addWidget(m_all);
    row->addWidget(m_stop);
    row->addWidget(m_progress, 1);
    m_progress->setTextVisible(true);
    m_state->setWordWrap(true);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_setup);
    layout->addLayout(row);
    layout->addWidget(m_state);
    layout->addWidget(m_view, 1);
    m_view->setPlaceholder(tr("A vision-language model, on your own server or at a service, looks for what measuring cannot find: a wrong class, an object "
                              "without a label, a caption that is not true. Try it on a few images first and judge what it finds."));

    connect(add, &QPushButton::clicked, this, [this] { addOwn({}); m_own->editItem(m_own->item(m_own->rowCount() - 1, 0)); });
    connect(m_fold, &QToolButton::clicked, this, [this] {
        m_setup->setVisible(!m_setup->isVisible());
        m_fold->setArrowType(m_setup->isVisible() ? Qt::DownArrow : Qt::RightArrow);
    });
    connect(m_which, &QComboBox::currentIndexChanged, this, [this] {
        m_sample->setVisible(m_which->currentData().toInt() == Sample);
        updateButtons();
    });
    connect(m_useSecond, &QCheckBox::toggled, this, [this](bool on) {
        m_second->setEnabled(on);
        updateButtons();
    });
    for (QCheckBox *box : {m_labels, m_missing, m_images, m_texts})
        connect(box, &QCheckBox::toggled, this, &VlmCheckPage::updateButtons);
    connect(m_first, &ServerChooser::changed, this, &VlmCheckPage::updateButtons);
    connect(m_second, &ServerChooser::changed, this, &VlmCheckPage::updateButtons);
    connect(m_own, &QTableWidget::itemChanged, this, &VlmCheckPage::updateButtons);
    connect(m_try, &QPushButton::clicked, this, [this] { start(true); });
    connect(m_all, &QPushButton::clicked, this, [this] { start(false); });
    connect(m_stop, &QPushButton::clicked, m_run, &VlmCheckRun::stop);
    connect(m_run, &VlmCheckRun::progress, this, &VlmCheckPage::showProgress);
    connect(m_run, &VlmCheckRun::finished, this, &VlmCheckPage::showResult);
    updateButtons();
}

void VlmCheckPage::addOwn(const VlmCheck::OwnQuestion &own)
{
    const int row = m_own->rowCount();
    m_own->insertRow(row);
    auto *finding = new QComboBox(m_own);
    finding->addItem(tr("yes"), true);
    finding->addItem(tr("no"), false);
    finding->setCurrentIndex(own.yesIsFinding ? 0 : 1);
    m_own->setCellWidget(row, 1, finding);
    auto *about = new QComboBox(m_own);
    about->addItem(tr("each image"), -2);
    about->addItem(tr("each object"), -1);
    for (const LabelClass &label : m_project.labelSchema().classes())
        about->addItem(tr("each %1").arg(label.name), label.id);
    about->setCurrentIndex(own.ofObjects ? std::max(1, about->findData(own.labelId)) : 0);
    m_own->setCellWidget(row, 2, about);
    auto *remove = new QToolButton(m_own);
    remove->setText(QStringLiteral("\u00d7"));
    remove->setToolTip(tr("Take this question out"));
    connect(remove, &QToolButton::clicked, this, [this, remove] {
        for (int i = 0; i < m_own->rowCount(); ++i) {
            if (m_own->cellWidget(i, 3) == remove) {
                m_own->removeRow(i);
                break;
            }
        }
        m_own->setVisible(m_own->rowCount() > 0);
        updateButtons();
    });
    m_own->setCellWidget(row, 3, remove);
    // Last: it says that the table has changed, and then the row is read.
    m_own->setItem(row, 0, new QTableWidgetItem(own.question));
    m_own->show();
}

VlmCheck::Options VlmCheckPage::options() const
{
    VlmCheck::Options options;
    options.labels = m_labels->isChecked();
    options.missing = m_missing->isChecked();
    options.images = m_images->isChecked();
    options.texts = m_texts->isChecked();
    options.about = m_about->text().simplified();
    for (int row = 0; row < m_own->rowCount(); ++row) {
        VlmCheck::OwnQuestion own;
        own.question = m_own->item(row, 0) ? m_own->item(row, 0)->text().simplified() : QString();
        if (own.question.isEmpty())
            continue;
        own.yesIsFinding = qobject_cast<QComboBox *>(m_own->cellWidget(row, 1))->currentData().toBool();
        const int about = qobject_cast<QComboBox *>(m_own->cellWidget(row, 2))->currentData().toInt();
        own.ofObjects = about != -2;
        own.labelId = std::max(-1, about);
        options.own.append(own);
    }
    return options;
}

QList<int> VlmCheckPage::frames() const
{
    QList<int> all;
    switch (m_which->currentData().toInt()) {
    case Searched:
        all = m_searched();
        break;
    case Flagged:
        all = m_flagged();
        break;
    default:
        all = QualityCheck::framesToRead(m_project);
        break;
    }
    all.removeIf([this](int frame) { return m_project.annotationsAt(frame).isLeftOut(); });
    return m_which->currentData().toInt() == Sample ? spread(all, m_sample->value()) : all;
}

void VlmCheckPage::updateButtons()
{
    const bool running = m_run->isRunning();
    const bool ready = m_project.hasSource() && !options().isEmpty() && m_first->isReady() && (!m_useSecond->isChecked() || m_second->isReady());
    m_try->setEnabled(ready && !running);
    m_all->setEnabled(ready && !running);
    m_stop->setVisible(running);
    m_progress->setVisible(running);
    m_own->setVisible(m_own->rowCount() > 0);
}

void VlmCheckPage::start(bool trial)
{
    VlmCheckRun::Setup setup;
    setup.options = options();
    setup.first = m_first->settings();
    if (m_useSecond->isChecked())
        setup.second = m_second->settings();
    setup.options.save();
    setup.first.save();
    QSettings settings;
    settings.setValue(QStringLiteral("ai/vlmCheck/useSecond"), m_useSecond->isChecked());
    settings.setValue(QStringLiteral("ai/vlmCheck/secondService"), m_second->settings().service);
    settings.setValue(QStringLiteral("ai/vlmCheck/secondUrl"), m_second->settings().url);
    settings.setValue(QStringLiteral("ai/vlmCheck/secondModel"), m_second->settings().model);

    QList<int> which = frames();
    if (trial) {
        // Images with something to ask about.
        which.removeIf([&](int frame) { return VlmCheck::targetsOn(m_project, frame, setup.options).isEmpty(); });
        which = spread(which, kTrial);
    }
    // The second model gets a part of them only: at most as many again.
    const int questions = VlmCheckRun::questionsFor(m_project, which, setup.options);
    QVector<ServerChooser::Use> uses{{setup.first, m_first->model(), questions}};
    if (setup.second)
        uses.append({*setup.second, m_second->model(), questions});
    if (!ServerChooser::confirm(this, uses))
        return;
    m_trial = trial;
    m_right = m_wrong = 0;
    QString error;
    m_mine = true;
    if (!m_run->start(which, setup, &error)) {
        m_mine = false;
        m_state->setText(error);
        return;
    }
    m_state->setText(tr("The models are looking. You can go on working meanwhile."));
    updateButtons();
}

void VlmCheckPage::showProgress(int done, int total, bool second)
{
    m_progress->setMaximum(std::max(1, total));
    m_progress->setValue(done);
    m_progress->setFormat(second ? tr("doubtful cases: %v of %m") : tr("%v of %m questions"));
    if (!m_stop->isVisible())
        updateButtons();
}

void VlmCheckPage::showResult()
{
    updateButtons();
    if (!m_mine)
        return;
    m_mine = false;
    const VlmCheckRun::Summary &summary = m_run->summary();
    m_view->setFindings(m_run->findings());
    int found = 0;
    for (const QualityCheck::Finding &finding : m_run->findings())
        found += int(finding.items.size());
    QStringList lines;
    if (!summary.error.isEmpty())
        lines << tr("Ended early: %1").arg(summary.error);
    else if (summary.stopped)
        lines << tr("Stopped. What was answered is kept; the next run goes on from there.");
    lines << tr("%1 things looked at on %2 images in %3, %4 findings.").arg(summary.targets).arg(summary.images).arg(duration(summary.seconds)).arg(found);
    if (summary.failed > 0)
        lines << tr("%1 without an answer (%2).").arg(summary.failed).arg(summary.problem);
    if (m_trial && !summary.stopped && summary.error.isEmpty() && summary.asked > 0) {
        const QList<int> all = frames();
        const int questions = VlmCheckRun::questionsFor(m_project, all, options());
        lines << tr("All %1 images would be %2 questions and take about %3. First judge these findings: put right what is wrong, and say "
                    "\"These Are Right\" where the model is mistaken.")
                     .arg(all.size()).arg(questions).arg(duration(summary.seconds / std::max(1, summary.targets) * questions));
    }
    if (found == 0 && summary.failed == 0 && summary.error.isEmpty())
        m_view->setPlaceholder(tr("The models object to nothing here."));
    m_state->setText(lines.join(QLatin1Char(' ')));
}

void VlmCheckPage::noteJudgement(int right, int wrong)
{
    m_right += right;
    m_wrong += wrong;
    const int all = m_right + m_wrong;
    if (all > 0)
        m_state->setText(tr("You judged %1 findings: the model was right in %2 (%3 %).").arg(all).arg(m_right).arg(std::lround(100.0 * m_right / all)));
}
