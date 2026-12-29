#include "trackpanel.h"

#include "../core/labelschema.h"
#include "../core/tracktimeline.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyle>
#include <QVBoxLayout>

namespace {
constexpr int kTrackIdRole = Qt::UserRole + 1;
}

TrackPanel::TrackPanel(QWidget *parent)
    : QWidget(parent)
    , m_startButton(new QPushButton(tr("Only the Selected Shapes"), this))
    , m_stopButton(new QPushButton("Stop Tracking", this))
    , m_followButton(new QPushButton(tr("Follow with SAM..."), this))
    , m_statusLabel(new QLabel("Idle", this))
    , m_trackList(new QListWidget(this))
    , m_prevKeyframeButton(new QPushButton("< Key", this))
    , m_nextKeyframeButton(new QPushButton("Key >", this))
    , m_deleteKeyframeButton(new QPushButton("Delete Keyframe", this))
    , m_endTrackButton(new QPushButton("End Track Here", this))
    , m_outsideButton(new QPushButton("Toggle Absent", this))
    , m_occludedButton(new QPushButton("Toggle Occluded", this))
    , m_deleteTrackButton(new QPushButton("Delete Track", this))
    , m_editButton(new QPushButton(tr("Correct Tracks"), this))
{
    m_trackList->setSelectionMode(QAbstractItemView::SingleSelection);
    m_prevKeyframeButton->setToolTip(QStringLiteral("Jump to the previous keyframe of this track"));
    m_nextKeyframeButton->setToolTip(QStringLiteral("Jump to the next keyframe of this track"));
    m_outsideButton->setToolTip(
        QStringLiteral("Mark the object absent from this frame until the next keyframe"));
    m_occludedButton->setToolTip(QStringLiteral("Mark the object present but hidden on this frame"));
    m_endTrackButton->setToolTip(QStringLiteral("Drop every keyframe from this frame onwards"));

    auto *keyframeRow = new QGridLayout;
    keyframeRow->addWidget(m_prevKeyframeButton, 0, 0);
    keyframeRow->addWidget(m_nextKeyframeButton, 0, 1);
    keyframeRow->addWidget(m_deleteKeyframeButton, 1, 0, 1, 2);
    keyframeRow->addWidget(m_outsideButton, 2, 0);
    keyframeRow->addWidget(m_occludedButton, 2, 1);
    keyframeRow->addWidget(m_endTrackButton, 3, 0, 1, 2);
    keyframeRow->addWidget(m_deleteTrackButton, 4, 0, 1, 2);
    auto *edits = new QMenu(this);
    edits->setToolTipsVisible(true);
    edits->setObjectName(QStringLiteral("menuTrackEdits"));
    for (const auto &[what, text, tip] : {
             std::tuple(QStringLiteral("split"), tr("Cut It Here"), tr("From this image on it is a track of its own: where a track went over to another object")),
             std::tuple(QStringLiteral("join"), tr("Join with Another..."), tr("Two tracks of the same object become one")),
             std::tuple(QStringLiteral("swap"), tr("Swap with Another from Here..."), tr("Two objects passed each other, and their tracks were mixed up")),
             std::tuple(QStringLiteral("boxes"), tr("Track from Single Shapes"), tr("The selected shape and those that follow it on the next images become one track"))}) {
        QAction *action = edits->addAction(text);
        action->setObjectName(QStringLiteral("trackEdit_") + what);
        action->setToolTip(tip);
        connect(action, &QAction::triggered, this, [this, what = what] { emit editRequested(what); });
    }
    m_editButton->setMenu(edits);
    keyframeRow->addWidget(m_editButton, 5, 0, 1, 2);

    // This panel carries a lot of controls. Without the scroll area their
    // combined minimum height becomes the dock's minimum, which in turn forces a
    // window taller than the screen on a laptop display.
    auto *content = new QWidget;
    auto *contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->addWidget(makeLive());
    m_startButton->setToolTip(tr("Tracks what is selected on this frame, and nothing else"));
    contentLayout->addWidget(m_startButton);
    m_stopButton->hide();       // for a run that an agent has begun
    contentLayout->addWidget(m_stopButton);
    m_followButton->setToolTip(tr("Slower and much better than tracking a box: outlines, several objects at once, and hidden ones are found again"));
    contentLayout->addWidget(m_followButton);
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setObjectName(QStringLiteral("trackStatus"));
    contentLayout->addWidget(new QLabel(QStringLiteral("Tracks"), content));
    contentLayout->addWidget(m_trackList, 1);
    contentLayout->addLayout(keyframeRow);

    m_trackList->setMinimumHeight(70);

    auto *scrollArea = new QScrollArea(this);
    scrollArea->setWidget(content);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // Only its height may be less than it needs: what is cut off at the side nobody finds.
    scrollArea->setMinimumWidth(content->minimumSizeHint().width() + style()->pixelMetric(QStyle::PM_ScrollBarExtent));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(scrollArea);

    connect(m_startButton, &QPushButton::clicked, this, &TrackPanel::startTrackingRequested);
    connect(m_stopButton, &QPushButton::clicked, this, &TrackPanel::stopTrackingRequested);
    connect(m_followButton, &QPushButton::clicked, this, &TrackPanel::followRequested);
    connect(m_trackList, &QListWidget::itemSelectionChanged, this, &TrackPanel::onSelectionChanged);
    connect(m_prevKeyframeButton, &QPushButton::clicked, this, &TrackPanel::onPreviousKeyframeClicked);
    connect(m_nextKeyframeButton, &QPushButton::clicked, this, &TrackPanel::onNextKeyframeClicked);
    connect(m_deleteKeyframeButton, &QPushButton::clicked, this, &TrackPanel::onDeleteKeyframeClicked);
    connect(m_endTrackButton, &QPushButton::clicked, this, &TrackPanel::onEndTrackClicked);
    connect(m_outsideButton, &QPushButton::clicked, this, &TrackPanel::onOutsideClicked);
    connect(m_occludedButton, &QPushButton::clicked, this, &TrackPanel::onOccludedClicked);
    connect(m_deleteTrackButton, &QPushButton::clicked, this, &TrackPanel::onDeleteTrackClicked);

    setTrackingActive(false);
    updateButtonStates();
}

void TrackPanel::setStatusText(const QString &text)
{
    m_statusLabel->setText(text);
}

void TrackPanel::setTrackingActive(bool active)
{
    m_startButton->setEnabled(!active);
    m_followButton->setEnabled(!active);
    m_stopButton->setEnabled(active);
    m_stopButton->setVisible(active && m_liveState == LiveTrackRun::State::Idle);
}

QWidget *TrackPanel::makeLive()
{
    auto *box = new QWidget;
    auto *layout = new QVBoxLayout(box);
    layout->setContentsMargins(0, 0, 0, 0);
    m_live = new QPushButton(box);
    m_live->setObjectName(QStringLiteral("liveTrack"));
    m_live->setDefault(true);
    m_liveStop = new QPushButton(tr("Stop"), box);
    m_liveStop->setObjectName(QStringLiteral("liveStop"));
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_live, 1);
    buttons->addWidget(m_liveStop);
    layout->addLayout(buttons);
    layout->addWidget(m_statusLabel);

    // One that is not seen any more: has it left, or is it here all the same?
    m_lostRow = new QWidget(box);
    m_lost = new QComboBox(m_lostRow);
    m_lost->setObjectName(QStringLiteral("liveLost"));
    auto *left = new QPushButton(tr("It Has Left"), m_lostRow);
    left->setObjectName(QStringLiteral("liveHasLeft"));
    left->setToolTip(tr("It is not looked for any more"));
    auto *here = new QPushButton(tr("Place It Here"), m_lostRow);
    here->setObjectName(QStringLiteral("livePlaceHere"));
    here->setToolTip(tr("Its last box comes back on this frame: move it to where the object is, and go on"));
    auto *lostLayout = new QGridLayout(m_lostRow);
    lostLayout->setContentsMargins(0, 0, 0, 0);
    lostLayout->addWidget(m_lost, 0, 0, 1, 2);
    lostLayout->addWidget(left, 1, 0);
    lostLayout->addWidget(here, 1, 1);
    layout->addWidget(m_lostRow);
    connect(left, &QPushButton::clicked, this, [this] { emit lostHasLeft(chosenLost()); });
    connect(here, &QPushButton::clicked, this, [this] { emit lostIsHere(chosenLost()); });

    m_model = new QComboBox(box);
    m_model->setObjectName(QStringLiteral("liveModel"));
    m_model->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_model->setMinimumContentsLength(8);
    m_model->setToolTip(tr("Automatic takes the small model on a processor and the better one on a graphics card"));
    m_step = new QSpinBox(box);
    m_step->setObjectName(QStringLiteral("liveStep"));
    m_step->setRange(1, 1000);
    m_step->setToolTip(tr("1: every frame. 5: every fifth one; the boxes on the frames between are filled in."));
    m_waitSeconds = new QDoubleSpinBox(box);
    m_waitSeconds->setObjectName(QStringLiteral("liveWait"));
    m_waitSeconds->setRange(0.0, 5.0);
    m_waitSeconds->setSingleStep(0.1);
    m_waitSeconds->setDecimals(1);
    m_waitSeconds->setSuffix(tr(" s"));
    m_waitSeconds->setToolTip(tr("How long each frame stays to be seen at least. 0: as fast as the computer can."));
    m_pauseLost = new QCheckBox(tr("lost or unsure"), box);
    m_pauseLost->setObjectName(QStringLiteral("livePauseLost"));
    m_pauseNew = new QCheckBox(tr("new object; look every"), box);
    m_pauseNew->setObjectName(QStringLiteral("livePauseNew"));
    m_pauseNew->setToolTip(tr("The detector looks for objects of your classes that have no label yet"));
    m_newEvery = new QSpinBox(box);
    m_newEvery->setObjectName(QStringLiteral("liveNewEvery"));
    m_newEvery->setRange(1, 1000);
    m_newEvery->setToolTip(tr("On one tracked frame in so many"));
    m_pauseOften = new QCheckBox(tr("after frames:"), box);
    m_pauseOften->setObjectName(QStringLiteral("livePauseOften"));
    m_often = new QSpinBox(box);
    m_often->setObjectName(QStringLiteral("liveOften"));
    m_often->setRange(1, 100000);
    auto *grid = new QGridLayout;
    grid->addWidget(new QLabel(tr("Model:"), box), 0, 0);
    grid->addWidget(m_model, 0, 1);
    grid->addWidget(new QLabel(tr("One frame in:"), box), 1, 0);
    grid->addWidget(m_step, 1, 1);
    grid->addWidget(new QLabel(tr("Show each for:"), box), 2, 0);
    grid->addWidget(m_waitSeconds, 2, 1);
    grid->addWidget(new QLabel(tr("Pause by itself:"), box), 3, 0, 1, 2);
    grid->addWidget(m_pauseLost, 4, 0, 1, 2);
    grid->addWidget(m_pauseNew, 5, 0);
    grid->addWidget(m_newEvery, 5, 1);
    grid->addWidget(m_pauseOften, 6, 0);
    grid->addWidget(m_often, 6, 1);
    layout->addLayout(grid);

    connect(m_live, &QPushButton::clicked, this, &TrackPanel::liveRequested);
    connect(m_liveStop, &QPushButton::clicked, this, &TrackPanel::liveStopRequested);
    const auto changed = [this] {
        m_newEvery->setEnabled(m_pauseNew->isChecked());
        m_often->setEnabled(m_pauseOften->isChecked());
        emit liveSettingsChanged(liveSettings());
    };
    connect(m_model, &QComboBox::activated, this, [this, changed](int index) {
        if (m_model->itemData(index).toString() == QLatin1String("more"))
            emit moreModelsRequested();
        else
            changed();
    });
    for (QSpinBox *spin : {m_step, m_newEvery, m_often})
        connect(spin, &QSpinBox::valueChanged, this, changed);
    connect(m_waitSeconds, &QDoubleSpinBox::valueChanged, this, changed);
    for (QCheckBox *tick : {m_pauseLost, m_pauseNew, m_pauseOften})
        connect(tick, &QCheckBox::toggled, this, changed);
    setLive(LiveTrackRun::State::Idle, {});
    return box;
}

int TrackPanel::chosenLost() const
{
    return m_lost->currentData().toInt();
}

LiveTrackRun::Settings TrackPanel::liveSettings() const
{
    LiveTrackRun::Settings s;
    s.model = m_model->currentData().toString();
    s.step = m_step->value();
    s.waitMs = qRound(m_waitSeconds->value() * 1000.0);
    s.pauseWhenLost = m_pauseLost->isChecked();
    s.pauseWhenNew = m_pauseNew->isChecked();
    s.lookForNew = m_newEvery->value();
    s.pauseEvery = m_pauseOften->isChecked() ? m_often->value() : 0;
    return s;
}

void TrackPanel::setLiveSettings(const LiveTrackRun::Settings &settings)
{
    const QSignalBlocker still[] = {QSignalBlocker(m_step), QSignalBlocker(m_waitSeconds), QSignalBlocker(m_pauseLost), QSignalBlocker(m_pauseNew),
                                    QSignalBlocker(m_newEvery), QSignalBlocker(m_pauseOften), QSignalBlocker(m_often)};
    m_model->setCurrentIndex(std::max(0, m_model->findData(settings.model)));
    m_step->setValue(settings.step);
    m_waitSeconds->setValue(settings.waitMs / 1000.0);
    m_pauseLost->setChecked(settings.pauseWhenLost);
    m_pauseNew->setChecked(settings.pauseWhenNew);
    m_newEvery->setValue(settings.lookForNew);
    m_newEvery->setEnabled(settings.pauseWhenNew);
    m_pauseOften->setChecked(settings.pauseEvery > 0);
    m_often->setValue(settings.pauseEvery > 0 ? settings.pauseEvery : 100);
    m_often->setEnabled(settings.pauseEvery > 0);
}

void TrackPanel::setLiveModels(const QVector<QPair<QString, QString>> &models, const QString &automatic)
{
    const QString chosen = m_model->currentData().toString();
    m_model->clear();
    m_model->addItem(automatic.isEmpty() ? tr("Automatic") : tr("Automatic (%1)").arg(automatic), QString());
    for (const auto &[name, id] : models)
        m_model->addItem(name, id);
    m_model->addItem(tr("Simple tracker (boxes, fast)"), QLatin1String(LiveTrackRun::kSimple));
    m_model->addItem(tr("Other models..."), QStringLiteral("more"));
    m_model->setCurrentIndex(std::max(0, m_model->findData(chosen)));
}

void TrackPanel::setLive(LiveTrackRun::State state, const QVector<QPair<int, QString>> &lost)
{
    using State = LiveTrackRun::State;
    m_liveState = state;
    const bool running = state == State::Running || state == State::Loading;
    m_live->setText(running ? tr("Pause") : state == State::Paused ? tr("Go On") : tr("Track From Here"));
    m_live->setToolTip(running ? tr("After the frame that is being looked at (Space, or a click on the image)")
                       : state == State::Paused ? tr("From this frame on, with everything on it as it is now (Space)")
                                                : tr("Finds all boxes and outlines of this frame on the next ones, while you watch"));
    m_liveStop->setEnabled(state != State::Idle);
    const int before = chosenLost();
    m_lost->clear();
    for (const auto &[track, name] : lost)
        m_lost->addItem(name, track);
    m_lost->setCurrentIndex(std::max(0, m_lost->findData(before)));
    m_lostRow->setVisible(state == State::Paused && !lost.isEmpty());
}

int TrackPanel::selectedTrackId() const
{
    const QListWidgetItem *item = m_trackList->currentItem();
    return item ? item->data(kTrackIdRole).toInt() : -1;
}

void TrackPanel::refresh(const TrackTimeline *timeline, const LabelSchema *schema, int currentFrame)
{
    m_timeline = timeline;
    m_currentFrame = currentFrame;

    const int previousSelection = selectedTrackId();

    // Rebuilding the list fires selection changes; suppress them so the caller
    // does not see a spurious trackSelected() for the row that just vanished.
    const QSignalBlocker blocker(m_trackList);
    m_trackList->clear();

    if (timeline) {
        for (int trackId : timeline->trackIds()) {
            const AnnoTrack *track = timeline->track(trackId);
            if (!track || track->isEmpty())
                continue;

            const LabelClass *label = schema ? schema->findClass(track->labelId()) : nullptr;
            const bool liveHere = track->shapeAt(currentFrame).has_value();
            const bool keyHere = track->hasKeyframeAt(currentFrame);

            QString state;
            if (keyHere)
                state = QStringLiteral(" [key]");
            else if (liveHere)
                state = QStringLiteral(" [interp]");

            const TrackKeyframe keyframe = track->keyframes().value(currentFrame);
            if (keyHere && keyframe.outside)
                state += QStringLiteral(" absent");
            else if (keyHere && keyframe.occluded)
                state += QStringLiteral(" occluded");

            auto *item = new QListWidgetItem(
                QStringLiteral("#%1 %2 · %3 · frames %4-%5 · %6 keys%7")
                    .arg(trackId)
                    .arg(label ? label->name : QStringLiteral("Unlabeled"))
                    .arg(shapeTypeToString(track->type()))
                    .arg(track->firstFrame() + 1)   // counted from 1, as everywhere in the UI
                    .arg(track->lastFrame() + 1)
                    .arg(track->keyframeCount())
                    .arg(state),
                m_trackList);
            item->setData(kTrackIdRole, trackId);

            if (label && label->color.isValid())
                item->setForeground(label->color);
            if (!liveHere)
                item->setToolTip(QStringLiteral("Not present on frame %1").arg(currentFrame + 1));

            if (trackId == previousSelection)
                m_trackList->setCurrentItem(item);
        }
    }

    updateButtonStates();
}

void TrackPanel::updateButtonStates()
{
    const int trackId = selectedTrackId();
    const AnnoTrack *track = m_timeline ? m_timeline->track(trackId) : nullptr;

    const bool hasTrack = track != nullptr;
    const bool keyHere = hasTrack && track->hasKeyframeAt(m_currentFrame);
    const bool liveHere = hasTrack && track->shapeAt(m_currentFrame).has_value();

    m_prevKeyframeButton->setEnabled(hasTrack && track->keyframeAtOrBefore(m_currentFrame - 1) >= 0);
    m_nextKeyframeButton->setEnabled(hasTrack && track->keyframeAfter(m_currentFrame) >= 0);
    // Removing the only keyframe would delete the track by the back door.
    m_deleteKeyframeButton->setEnabled(keyHere && track->keyframeCount() > 1);
    m_endTrackButton->setEnabled(hasTrack && m_currentFrame > track->firstFrame());
    m_outsideButton->setEnabled(hasTrack && (liveHere || keyHere));
    m_occludedButton->setEnabled(hasTrack && (liveHere || keyHere));
    m_deleteTrackButton->setEnabled(hasTrack);
}

void TrackPanel::onSelectionChanged()
{
    updateButtonStates();
    const int trackId = selectedTrackId();
    if (trackId >= 0)
        emit trackSelected(trackId);
}

void TrackPanel::onPreviousKeyframeClicked()
{
    const AnnoTrack *track = m_timeline ? m_timeline->track(selectedTrackId()) : nullptr;
    if (!track)
        return;
    const int frame = track->keyframeAtOrBefore(m_currentFrame - 1);
    if (frame >= 0)
        emit frameRequested(frame);
}

void TrackPanel::onNextKeyframeClicked()
{
    const AnnoTrack *track = m_timeline ? m_timeline->track(selectedTrackId()) : nullptr;
    if (!track)
        return;
    const int frame = track->keyframeAfter(m_currentFrame);
    if (frame >= 0)
        emit frameRequested(frame);
}

void TrackPanel::onDeleteKeyframeClicked()
{
    const int trackId = selectedTrackId();
    if (trackId >= 0)
        emit deleteKeyframeRequested(trackId, m_currentFrame);
}

void TrackPanel::onEndTrackClicked()
{
    const int trackId = selectedTrackId();
    if (trackId >= 0)
        emit endTrackRequested(trackId, m_currentFrame);
}

void TrackPanel::onOutsideClicked()
{
    const int trackId = selectedTrackId();
    if (trackId >= 0)
        emit toggleOutsideRequested(trackId, m_currentFrame);
}

void TrackPanel::onOccludedClicked()
{
    const int trackId = selectedTrackId();
    if (trackId >= 0)
        emit toggleOccludedRequested(trackId, m_currentFrame);
}

void TrackPanel::onDeleteTrackClicked()
{
    const int trackId = selectedTrackId();
    if (trackId >= 0)
        emit deleteTrackRequested(trackId);
}
