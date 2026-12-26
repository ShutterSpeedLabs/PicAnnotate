#ifndef SAMCONTROLLER_H
#define SAMCONTROLLER_H

#include "samsegmenter.h"

#include <QMetaType>
#include <QObject>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>

#include <opencv2/core.hpp>

#include <optional>

class Project;
class QThread;

Q_DECLARE_METATYPE(SamSegmenter::Prompt)
Q_DECLARE_METATYPE(SamSegmenter::Config)

// Lives on the SAM thread and owns the only segmenter.
class SamWorker : public QObject
{
    Q_OBJECT
public slots:
    void configure(const SamSegmenter::Config &config);
    void encode(quint64 encodeId, const cv::Mat &image);
    void decode(quint64 requestId, const SamSegmenter::Prompt &prompt, double polygonEpsilon);
    void release();

signals:
    // `provider` is where the encoder actually runs.
    void configured(bool ok, const QString &error, int provider);
    void encoded(quint64 encodeId, bool ok, const QString &error, int provider);
    void decoded(quint64 requestId, bool ok, const QVector<QPointF> &polygon, const QRectF &box,
                 float score, const QString &error);

private:
    SamSegmenter m_segmenter;
};

// Drives interactive SAM for the UI.
//
// Two timescales have to be reconciled: encoding a frame takes a second or
// more, while a click should feel instant. So encoding happens once per frame
// off the UI thread, and clicks turn into decode requests that are *coalesced* —
// if the user clicks again while a decode is running, the older request is
// dropped rather than queued, so the preview always chases the newest prompt
// instead of replaying a backlog.
class SamController : public QObject
{
    Q_OBJECT
public:
    explicit SamController(Project *project, QObject *parent = nullptr);
    ~SamController() override;

    // Turning this on loads the models and encodes the current frame.
    bool isActive() const { return m_active; }
    void setActive(bool active);

    bool isBusy() const { return m_encodeInFlight || m_decodeInFlight; }
    bool isEncoding() const { return m_encodeInFlight; }

    // True once the current frame's embedding is ready and prompts will answer.
    bool acceptsPrompts() const;

    // Replaces the prompt and asks for a new mask. Cheap to call on every click.
    void setPrompt(const SamSegmenter::Prompt &prompt);
    void clearPrompt();
    const SamSegmenter::Prompt &prompt() const { return m_prompt; }

    // The last mask produced, for the commit path.
    const QVector<QPointF> &previewPolygon() const { return m_previewPolygon; }
    float previewScore() const { return m_previewScore; }
    bool hasPreview() const { return m_previewPolygon.size() >= 3; }

    // Re-encodes when the playhead moves. A no-op while inactive.
    void onCurrentFrameChanged();

    // A different source is open: frame N of it is a different image, so every
    // embedding held or in flight is for the wrong picture.
    void onSourceChanged();

    // The selected SAM models or the execution provider changed: load them
    // again (now if SAM is on, else the next time it is switched on).
    void reloadModels();

    // Takes the models off the graphics card, for something that needs its memory. The tool
    // is switched off for that; on the processor it stays as it is.
    void release();

    // Douglas-Peucker tolerance for the mask outline, as a fraction of its
    // perimeter. Exposed because the right value is a matter of taste: low
    // keeps organic edges, high gives a polygon that is pleasant to hand-edit.
    double polygonEpsilon() const { return m_polygonEpsilon; }
    void setPolygonEpsilon(double epsilon);

signals:
    void statusChanged(const QString &text);
    void busyChanged(bool busy);
    void activeChanged(bool active);

    void previewChanged(const QVector<QPointF> &polygon, float score);
    void previewCleared();

    // Something went wrong that the user needs to see, rather than a status line.
    void failed(const QString &message);

private slots:
    void onConfigured(bool ok, const QString &error, int provider);
    void onEncoded(quint64 encodeId, bool ok, const QString &error, int provider);
    void onDecoded(quint64 requestId, bool ok, const QVector<QPointF> &polygon, const QRectF &box,
                   float score, const QString &error);

private:
    void ensureWorker();
    void startConfigure();
    void requestEncode();
    void dispatchPrompt();
    void setBusy();

    Project *m_project;
    QThread *m_thread = nullptr;
    SamWorker *m_worker = nullptr;

    bool m_active = false;
    bool m_configured = false;
    bool m_configuring = false;
    // The models changed while a configure was running; run it again after.
    bool m_reconfigureWanted = false;

    // What the worker was asked for, and where it ended up running.
    SamSegmenter::Config m_config;
    ExecutionProvider m_activeProvider = ExecutionProvider::Cpu;
    bool m_encodeInFlight = false;
    bool m_decodeInFlight = false;

    // A frame is identified by the source it came from as well as its index:
    // frame 0 of the folder opened a minute ago is not frame 0 of this one.
    struct FrameKey
    {
        int generation = -1;
        int frame = -1;
        bool isValid() const { return frame >= 0; }
        bool operator==(const FrameKey &other) const
        {
            return generation == other.generation && frame == other.frame;
        }
        bool operator!=(const FrameKey &other) const { return !(*this == other); }
    };
    FrameKey currentKey() const;

    int m_generation = 0;

    // What the worker holds, and what it is encoding now.
    FrameKey m_encodedKey;
    FrameKey m_encodingKey;
    quint64 m_nextEncodeId = 1;
    quint64 m_encodeId = 0;

    // The playhead moved while an encode was running. Only one encode is ever in
    // flight; when it lands, the frame on screen *then* is encoded, so scrubbing
    // through fifty frames costs one extra encode rather than fifty.
    bool m_encodeWanted = false;

    SamSegmenter::Prompt m_prompt;

    // Set when a prompt arrives while a decode is running. Only the newest is
    // kept — intermediate ones are stale the moment the next click lands.
    std::optional<SamSegmenter::Prompt> m_queuedPrompt;

    quint64 m_nextRequestId = 1;
    quint64 m_latestRequestId = 0;

    QVector<QPointF> m_previewPolygon;
    float m_previewScore = 0.0f;

    double m_polygonEpsilon = SamSegmenter::kHandTolerance;
    bool m_lastBusy = false;
};

#endif // SAMCONTROLLER_H
