#ifndef SAMVIDEO_H
#define SAMVIDEO_H

#include "inferencetypes.h"
#include "onnxsession.h"

#include <QJsonObject>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QVector>

#include <opencv2/core.hpp>

#include <deque>
#include <memory>
#include <vector>

class RemoteModel;

// Follows outlines through a video with a SAM that remembers: SAM 2.1, SAM 3 or EdgeTAM.
// (Ravi et al., "SAM 2: Segment Anything in Images and Videos", 2024.)
//
// Four networks, all in the folder of the first:
//
//   vision_encoder     the image -> what is where, in three sizes, once per frame
//   memory_attention   that, and what is remembered -> the same, with the object marked
//   mask_decoder       that, and on the first frame a box -> the mask, how sure, and the
//                      "pointer", 256 numbers that stand for the object
//   memory_encoder     that and the mask -> what is remembered of this frame
//
// What is remembered is kept here, for each object: the first frame, the six frames before
// this one, and the pointers of fifteen. The order of it all, and the numbers that say how
// long ago something was, are those of the reference implementation in Hugging Face's
// Transformers, whose results this gives.
//
// Not thread-safe: whoever runs one on a thread owns it.
class SamVideo
{
public:
    struct Config
    {
        QString modelId;
        QString path;       // of the vision encoder
        ExecutionProvider provider = ExecutionProvider::Cpu;
        QString key() const;
    };
    // The selected model, or the one with this id. UI thread only.
    static bool resolveConfig(Config *config, QString *error, const QString &modelId = QString());

    bool load(const Config &config, QString *error);
    void unload();
    bool isReady() const { return m_side > 0 || m_there; }
    ExecutionProvider activeProvider() const;

    struct Outcome
    {
        QVector<QPointF> outline;   // of the largest part, in pixels of the image
        QRectF box;                 // around all of it
        float sure = 0.0f;          // the model's guess at how well the mask fits, 0 to 1
        bool visible = false;       // else it is hidden or has left
    };

    // A new video of about `frames` frames that are looked at in order; whatever was
    // followed is forgotten.
    void begin(int frames);
    // Looks at the next frame. The objects are asked for after that.
    bool look(const cv::Mat &bgrImage, QString *error);
    // A new object on this frame, by the box around it. `outline`, where there is one, is
    // what is remembered instead of what SAM makes of the box.
    bool add(const QRectF &box, const QVector<QPointF> &outline, Outcome *outcome, QString *error);
    int objects() const { return m_there ? m_objectsThere : int(m_objects.size()); }
    // One that was added on an earlier frame. Each of them has to be asked on each frame.
    bool follow(int object, Outcome *outcome, QString *error);
    // One that nobody will ask for again. Its memory is freed; the numbers of the others stay.
    void forget(int object);

private:
    struct Memory
    {
        int frame = 0;
        std::vector<float> tokens, positions;   // m_memoryTokens rows of 64
    };
    struct Object
    {
        Memory first;
        std::vector<float> firstPointer;
        std::deque<Memory> recent;                                 // the last six
        std::deque<std::pair<int, std::vector<float>>> pointers;   // the last fifteen
    };

    bool decode(const Tensor &features, const std::vector<float> &points, const std::vector<qint32> &labels, Tensor *mask,
                float *present, float *fits, std::vector<float> *pointer, QString *error);
    bool remember(const Tensor &mask, float present, bool given, Memory *memory, QString *error);
    Tensor maskOf(const QVector<QPointF> &outline) const;
    Outcome outcomeOf(const Tensor &mask, float present, float fits) const;
    std::vector<float> pointerPositions(const std::vector<int> &ago) const;
    bool readTables(const QString &path, QString *error);

    // One question to the other computer, where the model runs there (see WorkPlace).
    bool askThere(const QString &what, const QJsonObject &args, const cv::Mat &image, Outcome *outcome, QString *error);

    std::shared_ptr<RemoteModel> m_there;
    int m_objectsThere = 0;
    bool m_lookedThere = false;     // it remembers something that cannot be brought back

    OnnxSession m_vision, m_attention, m_decoder, m_memory;
    QString m_loadedKey;
    int m_side = 0;             // the image goes in as m_side x m_side
    bool m_imageNet = true;     // normalised with ImageNet's numbers, else to -1..1

    std::vector<float> m_ageOfMemory;      // 7 rows of 64
    std::vector<float> m_nothingBefore;    // 256: added where there is no memory yet
    std::vector<float> m_ageWeights, m_ageBias;   // 64 x 256 and 64, empty without ages of pointers

    int m_frames = 0;
    int m_frame = -1;           // the one that was looked at last, from 0
    QSize m_image;
    QVector<Tensor> m_seen;     // feats0, feats1, feats2, pos2
    std::vector<float> m_flat, m_flatPositions;   // the last two, one row per place
    std::vector<Object> m_objects;
};

#endif // SAMVIDEO_H
