#ifndef EXAMPLEDETECTOR_H
#define EXAMPLEDETECTOR_H

#include "detector.h"
#include "onnxsession.h"

// Finds more of what is shown to it: one or more boxes around examples, and boxes around
// what it must not take for them. No words and no training. With OWLv2:
//
//   in   pixel_values [1, 3, 960, 960]    the image in the left upper corner of a grey square
//   out  for each of 60 x 60 places: a direction in space that says what is there, and a box
//
// The file from Hugging Face gives only what fits a text, so load() has it give the
// directions as well. An example is the direction of the place that shows it best, and
// what points the same way elsewhere is alike.
//
// Which place that is matters more than anything else: a car's window is glass and not a
// car. The one that stands out most from the background of its own image is taken. How far
// it stands out also gives the scale: 0 is as alike as that background, 1 is the example.
class ExampleDetector : public Detector
{
public:
    void setProvider(ExecutionProvider provider) override { m_provider = provider; }
    ExecutionProvider activeProvider() const override { return m_session.activeProvider(); }
    bool load(const ModelSpec &spec, const QString &modelPath, const QStringList &classNames, QString *error) override;
    QVector<Detection> detect(const cv::Mat &bgrImage, const DetectorOptions &options, QString *error) override;

    // What the network makes of an image.
    struct Seen
    {
        int places = 0;
        int length = 0;
        std::vector<float> directions;   // places x length, each of length 1
        QVector<QRectF> boxes;           // in pixels of the image
        const float *of(int place) const { return directions.data() + size_t(place) * size_t(length); }
    };
    // An example, ready to be compared with.
    struct Query
    {
        std::vector<float> direction;
        float background = 0.0f;         // how alike the background of its image is
        int classIndex = 0;
        QString className;
        bool counter = false;            // not like this one
        float standsOut() const { return 1.0f - background; }
    };
    // Below this an example looks like its background, and finds that.
    static constexpr float kStandsOut = 0.2f;

    // `others` are the boxes of further objects there, which are no background.
    static Query queryFrom(const Seen &seen, const QRectF &box, const QVector<QRectF> &others);
    // Of a class only the examples that stand out well next to its best one.
    static QVector<Query> bestOf(QVector<Query> queries);
    static QVector<Detection> compare(const Seen &seen, const QVector<Query> &queries, const DetectorOptions &options);
    // Whether these are the same examples on the same images. Those that are compared with are to
    // be kept meanwhile: a new image can be put where one was that is gone.
    static bool same(const QVector<DetectionExample> &some, const QVector<DetectionExample> &others);

private:
    bool look(const cv::Mat &bgrImage, Seen *seen, QString *error);

    OnnxSession m_session;
    ExecutionProvider m_provider = ExecutionProvider::Cpu;
    int m_side = 960;
    QVector<DetectionExample> m_queriesOf;   // the examples that these are of, with their images
    QVector<Query> m_queries;
};

#endif // EXAMPLEDETECTOR_H
