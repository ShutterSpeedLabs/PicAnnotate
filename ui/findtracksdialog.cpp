#include "findtracksdialog.h"

#include "../ai/modelmanager.h"
#include "../ai/textdetector.h"
#include "../core/project.h"

#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>

namespace {

const char *kByText = "tracks/find/byText";
const char *kPhrases = "ai/findText";
const char *kScore = "tracks/find/score";
const char *kSeconds = "tracks/find/seconds";

} // namespace

FindTracksDialog::FindTracksDialog(const Project &project, QWidget *parent)
    : QDialog(parent)
    , m_project(project)
    , m_byDetector(new QRadioButton(this))
    , m_byText(new QRadioButton(tr("Words that you write"), this))
    , m_classes(new QLineEdit(this))
    , m_phrases(new QLineEdit(this))
    , m_from(new QSpinBox(this))
    , m_to(new QSpinBox(this))
    , m_score(new QDoubleSpinBox(this))
    , m_seconds(new QDoubleSpinBox(this))
    , m_note(new QLabel(this))
{
    setWindowTitle(tr("Find Tracks"));
    auto *intro = new QLabel(
        tr("A model looks at every frame, and what it finds is linked into tracks: one for each object, with keyframes "
           "where its movement changes. Objects that have a track already are left out. All of it is one step to undo."),
        this);
    intro->setWordWrap(true);

    const ModelManager &manager = ModelManager::instance();
    const ModelSpec *detector = manager.selectedModel(ModelTask::Detection);
    m_byDetector->setText(tr("What the detector knows (%1)")
                              .arg(detector ? detector->displayName.section(QStringLiteral(" — "), 0, 0) : tr("none")));
    m_byDetector->setObjectName(QStringLiteral("tracksByDetector"));
    m_byText->setObjectName(QStringLiteral("tracksByText"));
    m_classes->setObjectName(QStringLiteral("tracksClasses"));
    m_phrases->setObjectName(QStringLiteral("tracksPhrases"));
    m_classes->setPlaceholderText(tr("everything, or for example: car, person"));
    m_phrases->setPlaceholderText(tr("for example: forklift, yellow helmet"));

    // The classes of the project that the detector knows are what is wanted, most likely.
    QStringList known;
    if (detector) {
        const QStringList names = manager.registry().classNamesFor(*detector);
        for (const LabelClass &label : project.labelSchema().classes()) {
            if (names.contains(label.name, Qt::CaseInsensitive))
                known.append(label.name);
        }
    }
    m_classes->setText(known.join(QStringLiteral(", ")));

    const QSettings settings;
    m_phrases->setText(settings.value(QLatin1String(kPhrases)).toString());
    const int frames = project.frameCount();
    for (QSpinBox *box : {m_from, m_to})
        box->setRange(1, std::max(1, frames));
    m_from->setValue(1);
    m_to->setValue(frames);
    m_from->setObjectName(QStringLiteral("tracksFrom"));
    m_to->setObjectName(QStringLiteral("tracksTo"));
    m_score->setRange(0.1, 0.95);
    m_score->setSingleStep(0.05);
    m_score->setToolTip(tr("Lower finds more objects, and more that are none. Boxes below it still continue an object."));
    m_seconds->setRange(0.0, 60.0);
    m_seconds->setSingleStep(0.1);
    m_seconds->setDecimals(1);
    m_seconds->setSuffix(tr(" s"));
    m_seconds->setValue(settings.value(QLatin1String(kSeconds), 0.3).toDouble());
    m_note->setWordWrap(true);

    auto *range = new QHBoxLayout;
    range->addWidget(m_from, 1);
    range->addWidget(new QLabel(tr("to"), this));
    range->addWidget(m_to, 1);
    auto *form = new QFormLayout;
    form->addRow(m_byDetector);
    form->addRow(tr("Only:"), m_classes);
    form->addRow(m_byText);
    form->addRow(tr("Words:"), m_phrases);
    form->addRow(tr("Frames:"), range);
    form->addRow(tr("Sure from score:"), m_score);
    form->addRow(tr("Leave out shorter than:"), m_seconds);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_start = buttons->addButton(tr("Find Tracks"), QDialogButtonBox::AcceptRole);
    m_start->setDefault(true);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addLayout(form);
    layout->addWidget(m_note);
    layout->addWidget(buttons);
    setMinimumWidth(460);

    for (QRadioButton *button : {m_byDetector, m_byText})
        connect(button, &QRadioButton::toggled, this, [this](bool on) {
            if (on) {
                // Finding by text gives lower scores to what it is as sure of.
                m_score->setValue(QSettings().value(QLatin1String(kScore) + (m_byText->isChecked() ? QStringLiteral("/text") : QString()),
                                                    m_byText->isChecked() ? 0.35 : 0.5).toDouble());
                refresh();
            }
        });
    connect(m_phrases, &QLineEdit::textChanged, this, &FindTracksDialog::refresh);
    connect(m_from, &QSpinBox::valueChanged, this, &FindTracksDialog::refresh);
    connect(m_to, &QSpinBox::valueChanged, this, &FindTracksDialog::refresh);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] { save(); accept(); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    (settings.value(QLatin1String(kByText)).toBool() ? m_byText : m_byDetector)->setChecked(true);
}

void FindTracksDialog::refresh()
{
    m_classes->setEnabled(m_byDetector->isChecked());
    m_phrases->setEnabled(m_byText->isChecked());
    const int frames = m_to->value() - m_from->value() + 1;
    QString note;
    if (frames < 2)
        note = tr("Tracks need at least two frames.");
    else if (ModelManager::instance().preferredProvider() == ExecutionProvider::Cpu)
        note = m_byText->isChecked() ? tr("%1 frames. Without a graphics card finding by text takes some seconds for each.").arg(frames)
                                     : tr("%1 frames. Without a graphics card that takes up to half a second for each.").arg(frames);
    else
        note = tr("%1 frames.").arg(frames);
    if (m_project.clipRate() <= 0.0)
        note += QLatin1Char(' ') + tr("These are images and not a video: the tracks only make sense if they were taken one after another.");
    m_note->setText(note);
    m_start->setEnabled(frames >= 2 && (m_byDetector->isChecked() || !TextDetector::phrasesFrom(m_phrases->text()).isEmpty()));
}

void FindTracksDialog::save() const
{
    QSettings settings;
    settings.setValue(QLatin1String(kByText), m_byText->isChecked());
    if (m_byText->isChecked())
        settings.setValue(QLatin1String(kPhrases), m_phrases->text());
    settings.setValue(QLatin1String(kScore) + (m_byText->isChecked() ? QStringLiteral("/text") : QString()), m_score->value());
    settings.setValue(QLatin1String(kSeconds), m_seconds->value());
}

AutoTrackRun::Settings FindTracksDialog::settings() const
{
    AutoTrackRun::Settings settings;
    if (m_byText->isChecked()) {
        settings.task = ModelTask::TextDetection;
        settings.phrases = TextDetector::phrasesFrom(m_phrases->text());
    } else {
        settings.onlyClasses = TextDetector::phrasesFrom(m_classes->text());
    }
    settings.from = m_from->value() - 1;
    settings.to = m_to->value() - 1;
    settings.score = float(m_score->value());
    settings.leastSeconds = m_seconds->value();
    return settings;
}
