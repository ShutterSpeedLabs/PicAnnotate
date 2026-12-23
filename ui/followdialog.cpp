#include "followdialog.h"

#include "../ai/labelmistakes.h"
#include "../ai/modelmanager.h"
#include "../core/project.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

const char kBoxesKey[] = "tracks/follow/boxes";

} // namespace

FollowDialog::FollowDialog(const Project &project, const QVector<int> &shapes, QWidget *parent)
    : QDialog(parent)
    , m_project(project)
    , m_from(project.currentIndex())
    , m_model(new QComboBox(this))
    , m_forward(new QRadioButton(tr("Forward, to frame"), this))
    , m_backward(new QRadioButton(tr("Back, to frame"), this))
    , m_to(new QSpinBox(this))
    , m_outlines(new QRadioButton(tr("An outline on every frame"), this))
    , m_boxes(new QRadioButton(tr("A box, with few keyframes"), this))
    , m_note(new QLabel(this))
{
    setWindowTitle(tr("Follow with SAM"));
    const QVector<AnnoShape> all = project.resolvedShapes(m_from);
    QStringList names;
    for (int index : shapes) {
        const AnnoShape shape = all.value(index);
        if (index < 0 || index >= all.size() || !FollowRun::canFollow(shape))
            continue;
        m_shapes.append(LabelMistakes::refOf(shape));
        const LabelClass *label = project.labelSchema().findClass(shape.labelId());
        names.append(label ? label->name : tr("no class"));
        m_boxTrack = m_boxTrack || (shape.trackId() >= 0 && shape.type() == ShapeType::Rect);
        m_noOutline = m_noOutline || (label && !label->allows(ShapeType::Polygon));
    }
    auto *intro = new QLabel((m_shapes.size() == 1 ? tr("SAM follows this object: %1.").arg(names.join(QString()))
                                                   : tr("SAM follows these %1 objects: %2.").arg(m_shapes.size()).arg(names.join(QStringLiteral(", "))))
                                 + QLatin1Char(' ')
                                 + tr("It notices when an object is hidden, and finds it again. Go through the result: where it goes wrong, "
                                      "correct that frame and follow again from there."),
                             this);
    intro->setWordWrap(true);

    const ModelManager &manager = ModelManager::instance();
    m_model->setObjectName(QStringLiteral("followModel"));
    for (const ModelSpec &spec : manager.registry().modelsForTask(ModelTask::SamVideo)) {
        if (manager.isUsable(spec.id))
            m_model->addItem(spec.displayName.section(QStringLiteral(" — "), 0, 0), spec.id);
    }
    const int chosen = m_model->findData(manager.selectedModelId(ModelTask::SamVideo));
    m_model->setCurrentIndex(std::max(0, chosen));
    m_model->addItem(tr("Other models..."), QString());
    auto *form = new QFormLayout;
    form->addRow(tr("Model:"), m_model);

    m_forward->setObjectName(QStringLiteral("followForward"));
    m_backward->setObjectName(QStringLiteral("followBackward"));
    m_to->setObjectName(QStringLiteral("followTo"));
    m_outlines->setObjectName(QStringLiteral("followOutlines"));
    m_boxes->setObjectName(QStringLiteral("followBoxes"));
    auto *ways = new QButtonGroup(this);
    ways->addButton(m_forward);
    ways->addButton(m_backward);
    auto *results = new QButtonGroup(this);
    results->addButton(m_outlines);
    results->addButton(m_boxes);
    auto *way = new QHBoxLayout;
    way->addWidget(m_forward);
    way->addWidget(m_backward);
    way->addWidget(m_to, 1);
    form->addRow(tr("Where to:"), way);
    auto *result = new QVBoxLayout;
    result->addWidget(m_outlines);
    result->addWidget(m_boxes);
    form->addRow(tr("Result:"), result);
    m_note->setWordWrap(true);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_start = buttons->addButton(tr("Follow"), QDialogButtonBox::AcceptRole);
    m_start->setDefault(true);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addLayout(form);
    layout->addWidget(m_note);
    layout->addWidget(buttons);
    setMinimumWidth(470);

    const int frames = project.frameCount();
    m_forward->setEnabled(m_from < frames - 1);
    m_backward->setEnabled(m_from > 0);
    const auto turn = [this, frames] {
        if (m_forward->isChecked()) {
            m_to->setRange(m_from + 2, frames);
            // Not the whole of a long video at once: a mistake in the middle spoils the rest.
            const double rate = m_project.clipRate() > 0.0 ? m_project.clipRate() : 25.0;
            m_to->setValue(std::min(frames, m_from + 1 + int(std::lround(rate * 10.0))));
        } else {
            m_to->setRange(1, m_from);
            m_to->setValue(1);
        }
        refresh();
    };
    connect(m_forward, &QRadioButton::toggled, this, turn);
    connect(m_to, &QSpinBox::valueChanged, this, &FollowDialog::refresh);
    connect(m_model, &QComboBox::activated, this, [this] {
        if (m_model->currentData().toString().isEmpty()) {
            m_model->setCurrentIndex(0);
            emit modelsRequested();
        } else {
            ModelManager::instance().setSelectedModelId(ModelTask::SamVideo, m_model->currentData().toString());
        }
        refresh();
    });
    connect(m_outlines, &QRadioButton::toggled, this, &FollowDialog::refresh);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (m_outlines->isEnabled())
            QSettings().setValue(QLatin1String(kBoxesKey), m_boxes->isChecked());
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    m_outlines->setEnabled(!m_boxTrack && !m_noOutline);
    m_outlines->setToolTip(m_boxTrack ? tr("A track of boxes stays one.")
                                      : m_noOutline ? tr("The class may not be drawn as a polygon. Allow it in Edit Class.") : QString());
    (m_outlines->isEnabled() && !QSettings().value(QLatin1String(kBoxesKey)).toBool() ? m_outlines : m_boxes)->setChecked(true);
    (m_forward->isEnabled() ? m_forward : m_backward)->setChecked(true);
    turn();
}

FollowRun::Settings FollowDialog::settings() const
{
    FollowRun::Settings settings;
    settings.from = m_from;
    settings.to = m_to->value() - 1;
    settings.shapes = m_shapes;
    settings.outlines = m_outlines->isChecked();
    return settings;
}

void FollowDialog::refresh()
{
    const QString model = m_model->currentData().toString();
    const int frames = std::abs(m_to->value() - 1 - m_from);
    const double seconds = FollowRun::usualMs(model) * (0.5 + 0.5 * std::max(1, int(m_shapes.size()))) * (frames + 1) / 1000.0;
    QString note = tr("%n frame(s), about %1.", nullptr, frames)
                       .arg(seconds < 90.0 ? tr("%n second(s)", nullptr, std::max(1, int(std::lround(seconds))))
                                           : tr("%n minute(s)", nullptr, int(std::lround(seconds / 60.0))));
    if (m_outlines->isChecked())
        note += QLatin1Char(' ') + tr("Every frame gets its own outline, so a correction changes that frame only.");
    if (m_project.clipRate() <= 0.0)
        note += QLatin1Char(' ') + tr("These are images and not a video: this only makes sense if they were taken one after another.");
    m_note->setText(note);
    m_start->setEnabled(!model.isEmpty() && !m_shapes.isEmpty() && frames > 0);
}
