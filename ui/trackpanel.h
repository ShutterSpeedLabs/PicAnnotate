#ifndef TRACKPANEL_H
#define TRACKPANEL_H

#include "../ai/livetrack.h"

#include <QWidget>

class LabelSchema;
class TrackTimeline;

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QPushButton;
class QSpinBox;

class TrackPanel : public QWidget
{
    Q_OBJECT
public:
    explicit TrackPanel(QWidget *parent = nullptr);

    // Redraws the track list. Called whenever tracks or the current frame change,
    // since the per-track state shown depends on where the playhead is.
    void refresh(const TrackTimeline *timeline, const LabelSchema *schema, int currentFrame);

    int selectedTrackId() const;

public slots:
    void setStatusText(const QString &text);

    // Swaps Start/Stop availability so the panel reflects whether a run owns the
    // playhead.
    void setTrackingActive(bool active);

    // How the live run is going: what its buttons say, and which objects are not seen.
    void setLive(LiveTrackRun::State state, const QVector<QPair<int, QString>> &lost);
    void setLiveSettings(const LiveTrackRun::Settings &settings);
    // The models for following that are here: name and id.
    void setLiveModels(const QVector<QPair<QString, QString>> &models, const QString &automatic);

signals:
    // Begin, pause or go on, whatever the button says.
    void liveRequested();
    void liveStopRequested();
    void liveSettingsChanged(const LiveTrackRun::Settings &settings);
    void moreModelsRequested();
    void lostHasLeft(int trackId);
    void lostIsHere(int trackId);

    void startTrackingRequested();
    void stopTrackingRequested();
    void followRequested();   // with SAM
    // "split", "join", "swap" of the selected track, or "boxes": make one of single shapes.
    void editRequested(const QString &what);

    void trackSelected(int trackId);
    void frameRequested(int frameIndex);
    void deleteTrackRequested(int trackId);
    void deleteKeyframeRequested(int trackId, int frameIndex);
    void endTrackRequested(int trackId, int frameIndex);
    void toggleOutsideRequested(int trackId, int frameIndex);
    void toggleOccludedRequested(int trackId, int frameIndex);

private slots:
    void onSelectionChanged();
    void onPreviousKeyframeClicked();
    void onNextKeyframeClicked();
    void onDeleteKeyframeClicked();
    void onEndTrackClicked();
    void onOutsideClicked();
    void onOccludedClicked();
    void onDeleteTrackClicked();

private:
    void updateButtonStates();
    QWidget *makeLive();
    LiveTrackRun::Settings liveSettings() const;
    int chosenLost() const;

    QPushButton *m_live = nullptr;
    QPushButton *m_liveStop = nullptr;
    QWidget *m_lostRow = nullptr;
    QComboBox *m_lost = nullptr;
    QComboBox *m_model = nullptr;
    QSpinBox *m_step = nullptr;
    QDoubleSpinBox *m_waitSeconds = nullptr;
    QCheckBox *m_pauseLost = nullptr;
    QCheckBox *m_pauseNew = nullptr;
    QSpinBox *m_newEvery = nullptr;
    QCheckBox *m_pauseOften = nullptr;
    QSpinBox *m_often = nullptr;
    LiveTrackRun::State m_liveState = LiveTrackRun::State::Idle;

    QPushButton *m_startButton;
    QPushButton *m_stopButton;
    QPushButton *m_followButton;
    QLabel *m_statusLabel;

    QListWidget *m_trackList;
    QPushButton *m_prevKeyframeButton;
    QPushButton *m_nextKeyframeButton;
    QPushButton *m_deleteKeyframeButton;
    QPushButton *m_endTrackButton;
    QPushButton *m_outsideButton;
    QPushButton *m_occludedButton;
    QPushButton *m_deleteTrackButton;
    QPushButton *m_editButton;

    const TrackTimeline *m_timeline = nullptr;
    int m_currentFrame = -1;
};

#endif // TRACKPANEL_H
