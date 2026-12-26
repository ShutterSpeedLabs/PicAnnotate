#include "yolodetector.h"

#include "bundledmodels.h"
#include "onnxmetadata.h"

#include "../core/fileio.h"

#include <numeric>
#include <QFileInfo>
#include <QObject>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>

namespace {

// Anchor counts run to tens of thousands while the attribute count is at most a
// few hundred, so the shorter axis of the head is the attribute axis. Used only
// when the expected attribute count does not identify the layout outright.
bool looksLikeAttributeMajor(int dim1, int dim2)
{
    return dim1 <= dim2;
}

// Anchor count of a YOLOv8-style head at strides 8, 16 and 32: 8400 for 640x640.
int anchorCountFor(const cv::Size &input)
{
    int count = 0;
    for (int stride : {8, 16, 32})
        count += ((input.width + stride - 1) / stride) * ((input.height + stride - 1) / stride);
    return count;
}

} // namespace

void YoloDetector::setProvider(ExecutionProvider provider, bool openCvOnly)
{
    m_provider = provider;
    m_openCvOnly = openCvOnly;
}

ExecutionProvider YoloDetector::activeProvider() const
{
    return m_session ? m_session->activeProvider() : ExecutionProvider::Cpu;
}

bool YoloDetector::load(const ModelSpec &spec, const QString &modelPath,
                        const QStringList &classNames, QString *error)
{
    // Always a fresh load: AutoAnnotator only asks when the model, its file or
    // its class list changed, and a same-path shortcut would miss a file
    // replaced in place.
    unload();

    if (!QFileInfo::exists(modelPath)) {
        if (error)
            *error = QObject::tr("Model file not found: %1").arg(modelPath);
        return false;
    }

    // What other detectors give can have a shape that passes for YOLO's.
    const QStringList outputs = OnnxMetadata::graph(modelPath).outputs;
    for (const char *other : {"logits", "pred_logits", "pred_boxes", "dets"}) {
        if (!outputs.contains(QLatin1String(other)))
            continue;
        if (error) {
            *error = QObject::tr("%1 is no YOLO model: it gives %2. Of the others, PicAnnotate reads exports of RF-DETR that give \"dets\" and "
                                 "\"labels\", and exports of D-FINE and RT-DETR that take \"pixel_values\" and give \"logits\" and \"pred_boxes\".")
                         .arg(QFileInfo(modelPath).fileName(), outputs.join(QStringLiteral(", ")));
        }
        return false;
    }

    if (!m_openCvOnly) {
        auto session = std::make_unique<OnnxSession>();
        if (session->load(modelPath, m_provider, nullptr)) {
            m_note = session->fallbackReason();
            m_session = std::move(session);
        }
    }
    if (!m_session && !loadOpenCv(modelPath, error))
        return false;

    // The file's own metadata names the classes it was trained on. The
    // catalogue's label set is only a guess, and a wrong one for any model
    // fine-tuned on other classes.
    const QHash<QString, QString> metadata = OnnxMetadata::read(modelPath);
    const QStringList metadataNames = OnnxMetadata::classNames(metadata);
    const QSize metadataSize = OnnxMetadata::inputSize(metadata);

    m_modelPath = modelPath;
    m_modelId = spec.id;
    if (!metadataNames.isEmpty()) {
        m_classNames = metadataNames;
        m_nameSource = NameSource::Metadata;
    } else {
        m_classNames = classNames;
        m_nameSource = classNames.isEmpty() ? NameSource::Generic : NameSource::Catalogue;
    }
    m_segmentation = spec.task == ModelTask::Segmentation;
    const QString kind = OnnxMetadata::task(metadata);
    const QSize points = OnnxMetadata::pointShape(metadata);
    m_points = !m_segmentation && kind == QLatin1String("pose") ? points.width() : 0;
    m_pointNumbers = m_points > 0 ? points.height() : 0;
    m_turned = !m_segmentation && kind == QLatin1String("obb");
    const QSize size = spec.inputSize.isValid() ? spec.inputSize
                       : metadataSize.isValid() ? metadataSize
                                                : QSize(640, 640);
    m_inputSize = cv::Size(size.width(), size.height());

    if (!probeOutputLayout(error)) {
        unload();
        return false;
    }

    m_loaded = true;
    return true;
}

bool YoloDetector::loadOpenCv(const QString &modelPath, QString *error)
{
    try {
        if (BundledModels::isEmbedded(modelPath)) {
            // Built into the executable: read straight from its memory.
            QString readError;
            const QByteArray bytes = BundledModels::bytes(modelPath, &readError);
            if (bytes.isEmpty()) {
                if (error)
                    *error = readError;
                return false;
            }
            m_net = cv::dnn::readNetFromONNX(bytes.constData(), size_t(bytes.size()));
        } else {
            m_net = cv::dnn::readNetFromONNX(FileIO::narrowPath(modelPath));
        }
    } catch (const cv::Exception &e) {
        if (error) {
            *error = QObject::tr("OpenCV could not read %1:\n%2\n\n"
                                 "Ultralytics exports need opset 12 — re-export with "
                                 "'yolo export ... opset=12 simplify=True'.")
                         .arg(QFileInfo(modelPath).fileName(), QString::fromUtf8(e.what()));
        }
        return false;
    }

    if (m_net.empty()) {
        if (error)
            *error = QObject::tr("%1 loaded as an empty network.").arg(QFileInfo(modelPath).fileName());
        return false;
    }

    m_net.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
    m_net.setPreferableTarget(cv::dnn::DNN_TARGET_CPU);
    return true;
}

bool YoloDetector::forward(const cv::Mat &letterboxed, std::vector<cv::Mat> *outputs, QString *error)
{
    outputs->clear();
    try {
        cv::Mat blob;
        cv::dnn::blobFromImage(letterboxed, blob, 1.0 / 255.0, m_inputSize, cv::Scalar(), true,
                               false);
        if (!m_session) {
            m_net.setInput(blob);
            m_net.forward(*outputs, m_net.getUnconnectedOutLayersNames());
            return true;
        }

        const float *values = blob.ptr<float>();
        const Tensor image = Tensor::fromFloats({1, 3, m_inputSize.height, m_inputSize.width},
                                                std::vector<float>(values, values + blob.total()));
        QVector<Tensor> results;
        if (!m_session->run({{m_session->inputNames().value(0), image}}, {}, &results, error))
            return false;
        for (const Tensor &result : std::as_const(results)) {
            if (result.type != Tensor::Type::Float32 || !result.isValid())
                continue;
            std::vector<int> shape;
            for (qint64 extent : result.shape)
                shape.push_back(int(extent));
            outputs->push_back(cv::Mat(int(shape.size()), shape.data(), CV_32F,
                                       const_cast<float *>(result.f32.data())).clone());
        }
        return true;
    } catch (const cv::Exception &e) {
        if (error)
            *error = QString::fromUtf8(e.what());
        return false;
    }
}

void YoloDetector::unload()
{
    m_net = cv::dnn::Net();
    m_session.reset();
    m_note.clear();
    m_loaded = false;
    m_segmentation = false;
    m_endToEnd = false;
    m_nameSource = NameSource::Generic;
    m_modelPath.clear();
    m_modelId.clear();
    m_classNames.clear();
    m_classCount = 0;
    m_points = m_pointNumbers = 0;
    m_turned = false;
    m_protoScale = 0.25;
}

bool YoloDetector::probeOutputLayout(QString *error)
{
    const cv::Mat blank(m_inputSize, CV_8UC3, cv::Scalar(114, 114, 114));

    std::vector<cv::Mat> outputs;
    QString reason;
    if (!forward(blank, &outputs, &reason)) {
        if (error) {
            *error = QObject::tr("A test run of %1 failed:\n%2")
                         .arg(QFileInfo(m_modelPath).fileName(), reason);
        }
        return false;
    }

    cv::Mat head;
    cv::Mat proto;
    if (!splitOutputs(outputs, &head, &proto, error))
        return false;

    const int dim1 = head.size[1];
    const int dim2 = head.size[2];
    const int extra = extraCount();
    const int anchors = anchorCountFor(m_inputSize);

    // End-to-end heads emit one row per final detection rather than one column
    // per anchor. Decoding one as an anchor grid produces garbage boxes, so
    // tell them apart before anything else.
    if (dim1 != anchors && dim2 != anchors && dim2 == 6 + extra) {
        if (m_turned) {
            if (error)
                *error = QObject::tr("%1 is an end-to-end model for turned boxes, which cannot be read yet. Export it with end2end=False.")
                             .arg(QFileInfo(m_modelPath).fileName());
            return false;
        }
        m_endToEnd = true;
        m_classCount = m_nameSource == NameSource::Generic ? 0 : int(m_classNames.size());
        if (m_segmentation) {
            if (proto.empty() || proto.dims != 4) {
                if (error) {
                    *error = QObject::tr("%1 is registered as a segmentation model but "
                                         "emitted no mask prototypes.")
                                 .arg(QFileInfo(m_modelPath).fileName());
                }
                return false;
            }
            m_protoScale = static_cast<double>(proto.size[3]) / m_inputSize.width;
        }
        return true;
    }

    // Prefer the axis whose length matches what the class names imply; then the
    // axis that is not the anchor count; then "the short axis is attributes".
    const int expected = m_classNames.isEmpty() ? -1 : 4 + int(m_classNames.size()) + extra;

    int attributes = 0;
    if (expected > 0 && dim1 == expected)
        attributes = dim1;
    else if (expected > 0 && dim2 == expected)
        attributes = dim2;
    else if (dim2 == anchors)
        attributes = dim1;
    else if (dim1 == anchors)
        attributes = dim2;
    else if (std::max(dim1, dim2) < anchors / 5) {
        // Other strides give another number, but never only some hundred.
        if (error)
            *error = QObject::tr("%1 is no YOLO model that can be read: it gives %2 x %3 numbers for an image.")
                         .arg(QFileInfo(m_modelPath).fileName()).arg(dim1).arg(dim2);
        return false;
    } else
        attributes = looksLikeAttributeMajor(dim1, dim2) ? dim1 : dim2;

    m_classCount = attributes - 4 - extra;
    if (m_classCount <= 0) {
        if (error) {
            *error = QObject::tr("%1 produced a %2x%3 head, which implies %4 classes. "
                                 "Either this is not a YOLOv8/YOLO11 %5 model, or it was "
                                 "exported with a layout this reader does not handle.")
                         .arg(QFileInfo(m_modelPath).fileName())
                         .arg(dim1)
                         .arg(dim2)
                         .arg(m_classCount)
                         .arg(m_segmentation ? QObject::tr("segmentation")
                                             : QObject::tr("detection"));
        }
        return false;
    }

    if (m_segmentation) {
        if (proto.empty() || proto.dims != 4) {
            if (error) {
                *error = QObject::tr("%1 is registered as a segmentation model but emitted no "
                                     "mask prototypes. Re-export it from a *-seg checkpoint.")
                             .arg(QFileInfo(m_modelPath).fileName());
            }
            return false;
        }
        m_protoScale = static_cast<double>(proto.size[3]) / m_inputSize.width;
    }

    // Catalogue names for a graph with a different class count belong to some
    // other model: "person, bicycle, car" on a three-class fine-tune would be
    // silently wrong labels. Numbered names are at least honest.
    if (m_classNames.size() != m_classCount && m_nameSource == NameSource::Catalogue) {
        m_classNames.clear();
        m_nameSource = NameSource::Generic;
    }
    while (m_classNames.size() < m_classCount)
        m_classNames.append(QObject::tr("class %1").arg(m_classNames.size()));
    if (m_classNames.size() > m_classCount)
        m_classNames = m_classNames.mid(0, m_classCount);

    return true;
}

bool YoloDetector::splitOutputs(const std::vector<cv::Mat> &outputs, cv::Mat *head, cv::Mat *proto,
                                QString *error) const
{
    for (const cv::Mat &output : outputs) {
        if (output.dims == 3 && head->empty())
            *head = output;
        else if (output.dims == 4 && proto->empty())
            *proto = output;
    }

    if (head->empty()) {
        if (error) {
            *error = QObject::tr("%1 produced no 3-D detection head (got %2 output(s)). "
                                 "This does not look like a YOLOv8/YOLO11 export.")
                         .arg(QFileInfo(m_modelPath).fileName())
                         .arg(outputs.size());
        }
        return false;
    }
    return true;
}

cv::Mat YoloDetector::headAsAttributeMajor(const cv::Mat &head) const
{
    const int dim1 = head.size[1];
    const int dim2 = head.size[2];
    const int attributes = 4 + m_classCount + extraCount();

    // Drop the batch dimension: a 3-D [1, a, b] Mat is contiguous, so this is a
    // reinterpretation rather than a copy.
    const cv::Mat flat(dim1, dim2, CV_32F, const_cast<float *>(head.ptr<float>()));

    if (dim1 == attributes)
        return flat;
    if (dim2 == attributes)
        return flat.t();

    return looksLikeAttributeMajor(dim1, dim2) ? flat : cv::Mat(flat.t());
}

QVector<Detection> YoloDetector::detect(const cv::Mat &bgrImage, const Options &options,
                                        QString *error)
{
    QVector<Detection> results;

    if (!m_loaded) {
        if (error)
            *error = QObject::tr("No detection model is loaded.");
        return results;
    }
    if (bgrImage.empty()) {
        if (error)
            *error = QObject::tr("The frame could not be decoded.");
        return results;
    }

    cv::Mat letterboxed;
    const ImageBlob::LetterboxTransform transform =
        ImageBlob::letterbox(bgrImage, &letterboxed, m_inputSize);

    std::vector<cv::Mat> outputs;
    QString reason;
    if (!forward(letterboxed, &outputs, &reason)) {
        if (error)
            *error = QObject::tr("Detection failed: %1").arg(reason);
        return results;
    }

    cv::Mat head;
    cv::Mat proto;
    if (!splitOutputs(outputs, &head, &proto, error))
        return results;

    if (m_endToEnd)
        return decodeEndToEnd(head, proto, bgrImage, transform, options);

    const cv::Mat attributes = headAsAttributeMajor(head);
    const int anchorCount = attributes.cols;
    const int coefficientOffset = 4 + m_classCount;

    std::vector<cv::Rect2d> boxes;
    std::vector<float> scores;
    std::vector<int> classIds;
    std::vector<int> anchors;
    boxes.reserve(256);
    scores.reserve(256);
    classIds.reserve(256);
    anchors.reserve(256);

    for (int a = 0; a < anchorCount; ++a) {
        // Best class for this anchor. YOLOv8 heads are already sigmoid-activated
        // and carry no separate objectness term, so the class score is the score.
        int bestClass = -1;
        float bestScore = options.confidenceThreshold;
        for (int c = 0; c < m_classCount; ++c) {
            const float score = attributes.at<float>(4 + c, a);
            if (score > bestScore) {
                bestScore = score;
                bestClass = c;
            }
        }
        if (bestClass < 0)
            continue;
        if (!options.classFilter.isEmpty() && !options.classFilter.contains(bestClass))
            continue;

        const float cx = attributes.at<float>(0, a);
        const float cy = attributes.at<float>(1, a);
        const float w = attributes.at<float>(2, a);
        const float h = attributes.at<float>(3, a);
        if (w <= 0.0f || h <= 0.0f)
            continue;

        boxes.emplace_back(cx - w / 2.0, cy - h / 2.0, w, h);
        scores.push_back(bestScore);
        classIds.push_back(bestClass);
        anchors.push_back(a);
    }

    if (boxes.empty())
        return results;

    // Suppressed within each class rather than across all of them, so a person
    // standing in front of a car does not delete the car: every class is moved
    // to a place of its own first. OpenCV has a function for this since 4.7, but
    // Ubuntu 24.04 comes with 4.6.
    std::vector<int> keep;
    if (m_turned) {
        // Ships side by side at an angle: their straight boxes overlap, they do not.
        std::vector<int> order(boxes.size());
        std::iota(order.begin(), order.end(), 0);
        std::sort(order.begin(), order.end(), [&scores](int a, int b) { return scores[size_t(a)] > scores[size_t(b)]; });
        const auto turned = [&](int i) {
            const cv::Rect2d &box = boxes[size_t(i)];
            return cv::RotatedRect(cv::Point2f(float(box.x + box.width / 2), float(box.y + box.height / 2)), cv::Size2f(float(box.width), float(box.height)),
                                   float(double(attributes.at<float>(coefficientOffset, anchors[size_t(i)])) * 180.0 / CV_PI));
        };
        for (int i : order) {
            const cv::RotatedRect one = turned(i);
            const bool twice = std::any_of(keep.begin(), keep.end(), [&](int other) {
                if (classIds[size_t(other)] != classIds[size_t(i)])
                    return false;
                std::vector<cv::Point2f> shared;
                const cv::RotatedRect kept = turned(other);
                if (cv::rotatedRectangleIntersection(one, kept, shared) == cv::INTERSECT_NONE || shared.size() < 3)
                    return false;
                std::vector<cv::Point2f> hull;
                cv::convexHull(shared, hull);
                const double both = cv::contourArea(hull);
                return both > double(options.nmsThreshold) * (double(one.size.area()) + double(kept.size.area()) - both);
            });
            if (!twice)
                keep.push_back(i);
        }
    }
    std::vector<cv::Rect> apart;
    apart.reserve(boxes.size());
    const int place = 2 * std::max(m_inputSize.width, m_inputSize.height);
    for (size_t i = 0; i < boxes.size(); ++i) {
        cv::Rect box(boxes[i]);
        box.x += classIds[i] * place;
        apart.push_back(box);
    }
    if (!m_turned)
        cv::dnn::NMSBoxes(apart, scores, options.confidenceThreshold, options.nmsThreshold, keep);

    const QRectF sourceBounds(0, 0, bgrImage.cols, bgrImage.rows);

    for (int index : keep) {
        if (results.size() >= options.maxDetections)
            break;

        const cv::Rect2d &networkBox = boxes[static_cast<size_t>(index)];
        const QRectF boxInNetwork(networkBox.x, networkBox.y, networkBox.width,
                                  networkBox.height);

        QRectF boxInSource = transform.toSource(boxInNetwork).intersected(sourceBounds);
        if (boxInSource.width() < 1.0 || boxInSource.height() < 1.0)
            continue;

        Detection detection;
        detection.box = boxInSource;
        detection.classIndex = classIds[static_cast<size_t>(index)];
        detection.className = classNameFor(detection.classIndex);
        detection.score = scores[static_cast<size_t>(index)];

        if (m_turned || m_points > 0) {
            const int anchor = anchors[static_cast<size_t>(index)];
            if (m_turned) {
                const QRectF straight = transform.toSource(boxInNetwork);
                detection.setTurned(straight.center(), straight.size(), double(attributes.at<float>(coefficientOffset, anchor)) * 180.0 / CV_PI);
            } else {
                readPoints([&](int i) { return attributes.at<float>(coefficientOffset + i, anchor); }, transform, &detection);
            }
        }
        if (m_segmentation && !proto.empty()) {
            const int anchor = anchors[static_cast<size_t>(index)];
            std::vector<float> coefficients(kMaskCoefficients);
            for (int k = 0; k < kMaskCoefficients; ++k)
                coefficients[static_cast<size_t>(k)] = attributes.at<float>(coefficientOffset + k, anchor);

            detection.polygon = decodeMask(proto, coefficients.data(), kMaskCoefficients,
                                           boxInNetwork, transform, options.polygonEpsilon);
        }

        results.append(detection);
    }

    return results;
}

void YoloDetector::readPoints(const std::function<float(int)> &number, const ImageBlob::LetterboxTransform &transform, Detection *detection) const
{
    for (int i = 0; i < m_points; ++i) {
        const int at = i * m_pointNumbers;
        detection->keypoints.append(transform.toSource(QPointF(double(number(at)), double(number(at + 1)))));
        detection->keypointScores.append(m_pointNumbers > 2 ? number(at + 2) : 1.0f);
    }
}

QString YoloDetector::classNameFor(int classIndex) const
{
    if (classIndex >= 0 && classIndex < m_classNames.size())
        return m_classNames.at(classIndex);
    return QObject::tr("class %1").arg(classIndex);
}

QVector<Detection> YoloDetector::decodeEndToEnd(const cv::Mat &head, const cv::Mat &proto,
                                                const cv::Mat &bgrImage,
                                                const ImageBlob::LetterboxTransform &transform,
                                                const Options &options) const
{
    QVector<Detection> results;

    const int rows = head.size[1];
    const int columns = head.size[2];
    const cv::Mat flat(rows, columns, CV_32F, const_cast<float *>(head.ptr<float>()));
    const QRectF sourceBounds(0, 0, bgrImage.cols, bgrImage.rows);

    // Rows come sorted by score, but nothing promises that; check every one.
    for (int r = 0; r < rows && results.size() < options.maxDetections; ++r) {
        const float *row = flat.ptr<float>(r);
        const float score = row[4];
        if (!(score >= options.confidenceThreshold))
            continue;

        const int classIndex = static_cast<int>(std::lround(row[5]));
        if (classIndex < 0)
            continue;
        if (!options.classFilter.isEmpty() && !options.classFilter.contains(classIndex))
            continue;

        const QRectF boxInNetwork(QPointF(row[0], row[1]), QPointF(row[2], row[3]));
        if (boxInNetwork.width() <= 0.0 || boxInNetwork.height() <= 0.0)
            continue;

        const QRectF boxInSource = transform.toSource(boxInNetwork).intersected(sourceBounds);
        if (boxInSource.width() < 1.0 || boxInSource.height() < 1.0)
            continue;

        Detection detection;
        detection.box = boxInSource;
        detection.classIndex = classIndex;
        detection.className = classNameFor(classIndex);
        detection.score = score;

        if (m_points > 0 && columns >= 6 + extraCount())
            readPoints([row](int i) { return row[6 + i]; }, transform, &detection);
        if (m_segmentation && !proto.empty() && columns >= 6 + kMaskCoefficients) {
            detection.polygon = decodeMask(proto, row + 6, kMaskCoefficients, boxInNetwork,
                                           transform, options.polygonEpsilon);
        }

        results.append(detection);
    }

    return results;
}

QVector<QPointF> YoloDetector::decodeMask(const cv::Mat &proto, const float *coefficients,
                                          int coefficientCount, const QRectF &boxInNetwork,
                                          const ImageBlob::LetterboxTransform &transform,
                                          double polygonEpsilon) const
{
    if (proto.dims != 4 || proto.size[1] != coefficientCount)
        return {};

    const int protoHeight = proto.size[2];
    const int protoWidth = proto.size[3];
    const int protoPixels = protoHeight * protoWidth;

    // A linear combination of the prototypes, weighted by this instance's
    // coefficients: (1 x 32) * (32 x H*W) -> (1 x H*W).
    const cv::Mat protoMat(coefficientCount, protoPixels, CV_32F,
                           const_cast<float *>(proto.ptr<float>()));
    const cv::Mat coefficientMat(1, coefficientCount, CV_32F, const_cast<float *>(coefficients));

    // Materialise the product before reshaping: cv::MatExpr is a lazy expression
    // and has no reshape().
    const cv::Mat combined = coefficientMat * protoMat;
    const cv::Mat logits = combined.reshape(1, protoHeight);

    // Work on the prototype cells the box touches, not the whole 160x160 grid:
    // the mask outside the box is discarded anyway, and an exp() per cell per
    // instance adds up over a batch run.
    const double scaleX = static_cast<double>(protoWidth) / transform.networkSize.width();
    const double scaleY = static_cast<double>(protoHeight) / transform.networkSize.height();

    const int x0 = std::max(0, static_cast<int>(std::floor(boxInNetwork.left() * scaleX)));
    const int y0 = std::max(0, static_cast<int>(std::floor(boxInNetwork.top() * scaleY)));
    const int x1 = std::min(protoWidth, static_cast<int>(std::ceil(boxInNetwork.right() * scaleX)));
    const int y1 = std::min(protoHeight, static_cast<int>(std::ceil(boxInNetwork.bottom() * scaleY)));
    if (x1 <= x0 || y1 <= y0)
        return {};

    cv::Mat cropped = logits(cv::Rect(x0, y0, x1 - x0, y1 - y0)).clone();

    cv::Mat negated;
    cv::exp(-cropped, negated);
    const cv::Mat probability = 1.0 / (1.0 + negated);

    // The box in source pixels, which is the area the mask is drawn into.
    const QRectF sourceBoxF = transform.toSource(boxInNetwork);
    const int left = std::max(0, static_cast<int>(std::floor(sourceBoxF.left())));
    const int top = std::max(0, static_cast<int>(std::floor(sourceBoxF.top())));
    const int right = std::min(transform.sourceSize.width(),
                               static_cast<int>(std::ceil(sourceBoxF.right())));
    const int bottom = std::min(transform.sourceSize.height(),
                                static_cast<int>(std::ceil(sourceBoxF.bottom())));
    const int width = right - left;
    const int height = bottom - top;
    if (width <= 0 || height <= 0)
        return {};

    // Map the cropped cells onto that area through their true position. The
    // cells cover a little more than the box (they are whole cells), and one
    // cell is several source pixels on a large frame — 24 for a 4K image — so
    // stretching the crop to the box's size, as this used to, shifted and
    // scaled the mask by up to a cell.
    //
    // Cell i's centre is at network x = (x0 + i + 0.5) / scaleX, which in
    // source pixels is (that - padX) / scale; output pixel j's centre is at
    // source x = left + j + 0.5.
    const double kx = 1.0 / (scaleX * transform.scale);
    const double ky = 1.0 / (scaleY * transform.scale);
    const double tx = ((x0 + 0.5) / scaleX - transform.padX) / transform.scale - left - 0.5;
    const double ty = ((y0 + 0.5) / scaleY - transform.padY) / transform.scale - top - 0.5;
    const cv::Mat cellsToBox = (cv::Mat_<double>(2, 3) << kx, 0.0, tx, 0.0, ky, ty);

    cv::Mat upscaled;
    cv::warpAffine(probability, upscaled, cellsToBox, cv::Size(width, height), cv::INTER_LINEAR,
                   cv::BORDER_REPLICATE);

    cv::Mat binary;
    cv::threshold(upscaled, binary, 0.5, 255.0, cv::THRESH_BINARY);
    binary.convertTo(binary, CV_8U);

    QVector<QPointF> polygon = ImageBlob::largestContourPolygon(binary, polygonEpsilon);
    for (QPointF &point : polygon)
        point += QPointF(left, top);

    return polygon;
}
