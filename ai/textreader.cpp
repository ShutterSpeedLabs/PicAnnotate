#include "textreader.h"

#include "bundledmodels.h"
#include "imageblob.h"

#include "../remote/codec.h"
#include "../remote/remotemodel.h"
#include "../remote/workplace.h"

#include <QJsonObject>
#include <QJsonArray>
#include <QFile>
#include <QObject>
#include <QRectF>

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace {

// What the networks were trained with (their inference.yml).
constexpr float kInkThreshold = 0.3f;      // a pixel belongs to a line of text
constexpr double kLineThreshold = 0.6;     // an area is one
constexpr double kGrow = 1.5;              // the finder marks a line's core; this is its full size
constexpr int kReaderHeight = 48;
constexpr int kReaderWidth = 320;          // narrower lines are filled up to this
constexpr int kMostLines = 1000;
constexpr int kBatch = 6;

// Clockwise from the top left, whichever way the box is turned.
std::array<cv::Point2f, 4> inOrder(const cv::RotatedRect &box)
{
    std::array<cv::Point2f, 4> p;
    box.points(p.data());
    std::sort(p.begin(), p.end(), [](const cv::Point2f &a, const cv::Point2f &b) { return a.x < b.x; });
    if (p[0].y > p[1].y)
        std::swap(p[0], p[1]);   // the two on the left
    if (p[2].y > p[3].y)
        std::swap(p[2], p[3]);   // the two on the right
    return {p[0], p[2], p[3], p[1]};
}

QRectF boundsOf(const TextReader::Line &line)
{
    QRectF r;
    for (const QPointF &p : line.corners)
        r = r.isNull() ? QRectF(p, QSizeF(1e-6, 1e-6)) : r.united(QRectF(p, QSizeF(1e-6, 1e-6)));
    return r;
}

double median(std::vector<double> values)
{
    if (values.empty())
        return 0.0;
    std::nth_element(values.begin(), values.begin() + values.size() / 2, values.end());
    return values[values.size() / 2];
}

// Rows from top to bottom, each from left to right.
void sortRows(QVector<TextReader::Line> *lines)
{
    std::stable_sort(lines->begin(), lines->end(), [](const TextReader::Line &a, const TextReader::Line &b) {
        return boundsOf(a).center().y() < boundsOf(b).center().y();
    });
    QVector<TextReader::Line> sorted;
    for (int from = 0; from < lines->size();) {
        const QRectF first = boundsOf(lines->at(from));
        int to = from + 1;
        // In the row while its middle is within the first one's height.
        while (to < lines->size() && boundsOf(lines->at(to)).center().y() < first.center().y() + first.height() / 2)
            ++to;
        std::stable_sort(lines->begin() + from, lines->begin() + to,
                         [](const TextReader::Line &a, const TextReader::Line &b) {
                             return boundsOf(a).left() < boundsOf(b).left();
                         });
        for (; from < to; ++from)
            sorted.append(lines->at(from));
    }
    *lines = sorted;
}

} // namespace

QStringList TextReader::readLetters(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QObject::tr("The text reader's letters could not be read from %1.").arg(path);
        return {};
    }
    // The one list of the file that matters, as YAML writes it: "  - X", quoted
    // where the letter means something in YAML.
    QStringList letters;
    bool inList = false;
    const QStringList rows = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    for (QString row : rows) {
        if (row.endsWith(QLatin1Char('\r')))
            row.chop(1);
        if (!inList) {
            inList = row.trimmed() == QLatin1String("character_dict:");
            continue;
        }
        const qsizetype dash = row.indexOf(QLatin1Char('-'));
        if (dash < 0 || !row.left(dash).trimmed().isEmpty() || row.size() < dash + 3)
            break;
        QString letter = row.mid(dash + 2);
        if (letter.size() >= 2 && letter.startsWith(QLatin1Char('\'')) && letter.endsWith(QLatin1Char('\''))) {
            letter = letter.mid(1, letter.size() - 2).replace(QLatin1String("''"), QLatin1String("'"));
        } else if (letter.size() >= 2 && letter.startsWith(QLatin1Char('"')) && letter.endsWith(QLatin1Char('"'))) {
            letter = letter.mid(1, letter.size() - 2);
            if (letter.startsWith(QLatin1String("\\u")))
                letter = QString(QChar(letter.mid(2).toUShort(nullptr, 16)));
            else if (letter.size() == 2 && letter.at(0) == QLatin1Char('\\'))
                letter = letter.mid(1);
        }
        letters.append(letter);
    }
    if (letters.isEmpty()) {
        if (error)
            *error = QObject::tr("%1 has no list of letters.").arg(path);
        return {};
    }
    letters.append(QStringLiteral(" "));   // the networks number the space last
    return letters;
}

ExecutionProvider TextReader::activeProvider() const
{
    return m_there ? m_there->provider() : m_reader.activeProvider();
}

bool TextReader::load(const Config &config, QString *error)
{
    m_there.reset();
    if (WorkPlace::isAway()) {
        QString why;
        auto there = std::make_shared<RemoteModel>(QStringLiteral("reader"));
        if (!there->load({{QStringLiteral("finder"), config.finderPath}, {QStringLiteral("reader"), config.readerPath}}, {}, &why)) {
            if (error)
                *error = why;
            return false;
        }
        m_there = there;
        return true;
    }
    m_finder.unload();
    m_reader.unload();
    m_letters = readLetters(config.lettersPath, error);
    if (m_letters.isEmpty())
        return false;
    if (!m_finder.load(config.finderPath, config.provider, error)
        || !m_reader.load(config.readerPath, config.provider, error)) {
        m_finder.unload();
        m_reader.unload();
        return false;
    }
    const QVector<QVector<qint64>> shapes = m_reader.outputShapes();
    const qint64 classes = shapes.isEmpty() || shapes.first().size() != 3 ? -1 : shapes.first().at(2);
    if (classes > 0 && classes != m_letters.size() + 1) {
        if (error) {
            *error = QObject::tr("The text reader knows %1 letters, but its list has %2. The files do not belong "
                                 "together.").arg(classes - 1).arg(m_letters.size());
        }
        m_finder.unload();
        m_reader.unload();
        return false;
    }
    return true;
}

QVector<QVector<QPointF>> TextReader::findLines(const cv::Mat &image, const Options &options, QString *error)
{
    const double scale = std::min(1.0, double(options.longestSide) / std::max(image.cols, image.rows));
    const auto side = [scale](int pixels) { return std::max(32, int(std::lround(pixels * scale / 32.0)) * 32); };
    const cv::Size size(side(image.cols), side(image.rows));
    cv::Mat small;
    cv::resize(image, small, size, 0, 0, scale < 1.0 ? cv::INTER_AREA : cv::INTER_LINEAR);

    // Trained on images in OpenCV's order of colours, with these numbers in that order.
    const Tensor input = ImageBlob::toNchwFloat(small, false, 255.0, cv::Scalar(0.485, 0.456, 0.406),
                                                cv::Scalar(0.229, 0.224, 0.225));
    QVector<Tensor> outputs;
    if (!m_finder.run({{m_finder.inputNames().value(0), input}}, {}, &outputs, error))
        return {};
    if (outputs.isEmpty() || outputs.first().rank() != 4 || outputs.first().dim(2) != size.height
        || outputs.first().dim(3) != size.width) {
        if (error)
            *error = QObject::tr("The network that finds text gave an answer of an unexpected size.");
        return {};
    }
    const cv::Mat heat(size.height, size.width, CV_32F, outputs.first().f32.data());
    cv::Mat ink;
    cv::compare(heat, kInkThreshold, ink, cv::CMP_GT);
    std::vector<std::vector<cv::Point>> outlines;
    cv::findContours(ink, outlines, cv::RETR_LIST, cv::CHAIN_APPROX_SIMPLE);

    const double sx = double(image.cols) / size.width;
    const double sy = double(image.rows) / size.height;
    QVector<QVector<QPointF>> found;
    for (const std::vector<cv::Point> &outline : outlines) {
        if (int(found.size()) >= kMostLines)
            break;
        cv::RotatedRect box = cv::minAreaRect(outline);
        if (std::min(box.size.width, box.size.height) < 2.f)
            continue;

        // How sure the network is inside the box, on average.
        std::array<cv::Point2f, 4> corners = inOrder(box);
        cv::Rect area = cv::boundingRect(std::vector<cv::Point2f>(corners.begin(), corners.end()))
                        & cv::Rect(0, 0, size.width, size.height);
        if (area.empty())
            continue;
        cv::Mat inside = cv::Mat::zeros(area.size(), CV_8U);
        std::vector<cv::Point> shifted;
        for (const cv::Point2f &p : corners)
            shifted.emplace_back(cvRound(p.x) - area.x, cvRound(p.y) - area.y);
        cv::fillPoly(inside, std::vector<std::vector<cv::Point>>{shifted}, cv::Scalar(255));
        if (cv::mean(heat(area), inside)[0] < kLineThreshold)
            continue;

        const float w = box.size.width, h = box.size.height;
        const float grow = float(kGrow * w * h / (2.0 * (w + h)));
        box.size = cv::Size2f(w + 2 * grow, h + 2 * grow);
        corners = inOrder(box);
        QVector<QPointF> line;
        for (const cv::Point2f &p : corners)
            line.append(QPointF(std::clamp(p.x * sx, 0.0, double(image.cols)), std::clamp(p.y * sy, 0.0, double(image.rows))));
        const double across = std::hypot(line[1].x() - line[0].x(), line[1].y() - line[0].y());
        const double down = std::hypot(line[3].x() - line[0].x(), line[3].y() - line[0].y());
        if (across < 4 || down < 4)
            continue;
        found.append(line);
    }
    return found;
}

bool TextReader::readLines(const cv::Mat &image, QVector<Line> *lines, QString *error)
{
    // A line that is much taller than wide runs upwards or downwards: it is read both
    // ways, and the one that makes more sense counts.
    struct Reading
    {
        int line;
        QVector<QPointF> corners;
    };
    std::vector<cv::Mat> strips;
    std::vector<Reading> readings;
    for (int index = 0; index < lines->size(); ++index) {
        const Line &line = lines->at(index);
        const auto length = [&line](int a, int b) {
            return std::hypot(line.corners[a].x() - line.corners[b].x(), line.corners[a].y() - line.corners[b].y());
        };
        const int w = std::max(1, int(std::lround(std::max(length(0, 1), length(3, 2)))));
        const int h = std::max(1, int(std::lround(std::max(length(0, 3), length(1, 2)))));
        std::vector<cv::Point2f> from;
        for (const QPointF &p : line.corners)
            from.emplace_back(float(p.x()), float(p.y()));
        const std::vector<cv::Point2f> to{{0, 0}, {float(w), 0}, {float(w), float(h)}, {0, float(h)}};
        cv::Mat strip;
        cv::warpPerspective(image, strip, cv::getPerspectiveTransform(from, to), cv::Size(w, h), cv::INTER_CUBIC,
                            cv::BORDER_REPLICATE);
        const QVector<QPointF> &c = line.corners;
        if (h < 1.5 * w) {
            strips.push_back(strip);
            readings.push_back({index, c});
            continue;
        }
        cv::Mat turned;
        cv::rotate(strip, turned, cv::ROTATE_90_COUNTERCLOCKWISE);
        strips.push_back(turned);
        readings.push_back({index, {c[1], c[2], c[3], c[0]}});
        cv::Mat other;
        cv::rotate(strip, other, cv::ROTATE_90_CLOCKWISE);
        strips.push_back(other);
        readings.push_back({index, {c[3], c[0], c[1], c[2]}});
    }

    // Lines of about the same length together, so that little of a batch is empty.
    std::vector<int> order(strips.size());
    std::iota(order.begin(), order.end(), 0);
    const auto ratio = [&strips](int i) { return double(strips[i].cols) / strips[i].rows; };
    std::sort(order.begin(), order.end(), [&](int a, int b) { return ratio(a) < ratio(b); });

    for (size_t start = 0; start < order.size(); start += kBatch) {
        const int count = int(std::min(order.size() - start, size_t(kBatch)));
        const double widest = ratio(order[start + count - 1]);
        const int width = std::max(kReaderWidth, int(std::ceil(kReaderHeight * widest)));
        std::vector<float> values(size_t(count) * 3 * kReaderHeight * width, 0.f);
        for (int k = 0; k < count; ++k) {
            const cv::Mat &strip = strips[order[start + k]];
            const int w = std::clamp(int(std::ceil(kReaderHeight * ratio(order[start + k]))), 1, width);
            cv::Mat scaled;
            cv::resize(strip, scaled, cv::Size(w, kReaderHeight));
            for (int y = 0; y < kReaderHeight; ++y) {
                const uchar *row = scaled.ptr<uchar>(y);
                for (int x = 0; x < w; ++x) {
                    for (int c = 0; c < 3; ++c)
                        values[((size_t(k) * 3 + c) * kReaderHeight + y) * width + x] = row[3 * x + c] / 127.5f - 1.f;
                }
            }
        }
        QVector<Tensor> outputs;
        const Tensor input = Tensor::fromFloats({count, 3, kReaderHeight, width}, std::move(values));
        if (!m_reader.run({{m_reader.inputNames().value(0), input}}, {}, &outputs, error))
            return false;
        const Tensor answer = outputs.value(0);
        if (answer.rank() != 3 || answer.dim(0) != count || answer.dim(2) != m_letters.size() + 1) {
            if (error)
                *error = QObject::tr("The text reader's answer does not match its list of letters.");
            return false;
        }
        const int steps = int(answer.dim(1)), classes = int(answer.dim(2));
        for (int k = 0; k < count; ++k) {
            // The surest letter at each step; the same letter again is the same letter,
            // unless "nothing" (0) came between.
            const Reading &reading = readings[order[start + k]];
            QString text;
            const float *p = answer.f32.data() + size_t(k) * steps * classes;
            int before = 0, letters = 0;
            double sum = 0.0;
            for (int t = 0; t < steps; ++t, p += classes) {
                const int best = int(std::max_element(p, p + classes) - p);
                if (best != 0 && best != before) {
                    text += m_letters.at(best - 1);
                    sum += p[best];
                    ++letters;
                }
                before = best;
            }
            Line &line = (*lines)[reading.line];
            const double score = letters ? sum / letters : 0.0;
            if (line.text.isEmpty() || score > line.score)
                line = {reading.corners, text.simplified(), score};
        }
    }
    return true;
}

QVector<TextReader::Line> TextReader::read(const cv::Mat &image, const Options &options, QString *error)
{
    if (!isLoaded() || image.empty() || image.type() != CV_8UC3) {
        if (error)
            *error = QObject::tr("The text reader is not ready, or the image cannot be read.");
        return {};
    }
    if (m_there) {
        QString why;
        QVector<Line> lines;
        const auto answer = m_there->ask(QStringLiteral("read"), {{"least", options.leastScore}, {"longest", options.longestSide}}, image, &why);
        if (!answer) {
            if (error)
                *error = why;
            return lines;
        }
        for (const QJsonValue &one : answer->data[QStringLiteral("lines")].toArray())
            lines.append({RemoteCodec::toPoints(one[QStringLiteral("corners")]), one[QStringLiteral("text")].toString(), one[QStringLiteral("score")].toDouble()});
        return lines;
    }
    try {
        QString problem;
        QVector<Line> lines;
        for (const QVector<QPointF> &corners : findLines(image, options, &problem))
            lines.append({corners, QString(), 0.0});
        if (problem.isEmpty() && !lines.isEmpty())
            readLines(image, &lines, &problem);
        if (!problem.isEmpty()) {
            if (error)
                *error = problem;
            return {};
        }
        lines.removeIf([&options](const Line &line) {
            return line.text.isEmpty() || line.score < options.leastScore;
        });
        sortForReading(&lines);
        return lines;
    } catch (const cv::Exception &e) {
        if (error)
            *error = QString::fromUtf8(e.what());
        return {};
    }
}

void TextReader::sortForReading(QVector<Line> *lines)
{
    // Two columns of running text are read one after the other, while the columns of
    // a table belong together row by row. Running text has many long lines.
    if (lines->size() >= 6) {
        QVector<QRectF> boxes;
        for (const Line &line : std::as_const(*lines))
            boxes.append(boundsOf(line));
        std::vector<double> heights;
        for (const QRectF &box : std::as_const(boxes))
            heights.push_back(box.height());
        const double height = median(heights);

        QVector<int> byLeft(lines->size());
        std::iota(byLeft.begin(), byLeft.end(), 0);
        std::sort(byLeft.begin(), byLeft.end(), [&boxes](int a, int b) { return boxes[a].left() < boxes[b].left(); });
        double right = boxes[byLeft.first()].right();
        for (int i = 1; i < byLeft.size(); ++i) {
            if (boxes[byLeft[i]].left() > right + 0.5 * height) {
                QVector<Line> here, there;
                std::vector<double> longHere, longThere;
                for (int k = 0; k < byLeft.size(); ++k) {
                    const QRectF &box = boxes[byLeft[k]];
                    (k < i ? here : there).append(lines->at(byLeft[k]));
                    (k < i ? longHere : longThere).push_back(box.width() / std::max(1.0, box.height()));
                }
                if (here.size() >= 3 && there.size() >= 3 && median(longHere) >= 8 && median(longThere) >= 8) {
                    sortForReading(&here);
                    sortForReading(&there);
                    *lines = here + there;
                    return;
                }
            }
            right = std::max(right, boxes[byLeft[i]].right());
        }
    }
    sortRows(lines);
}

QString TextReader::joined(const QVector<Line> &lines)
{
    QString text;
    QRectF before;
    for (const Line &line : lines) {
        const QRectF box = boundsOf(line);
        if (!text.isEmpty()) {
            const bool sameRow = box.center().y() < before.center().y() + before.height() / 2
                                 && box.center().y() > before.center().y() - before.height() / 2
                                 && box.left() > before.left();
            text += sameRow ? QLatin1Char(' ') : QLatin1Char('\n');
        }
        text += line.text;
        before = box;
    }
    return text;
}

QString TextReader::languageOf(const QString &text)
{
    int devanagari = 0, latin = 0;
    for (const QChar c : text) {
        if (c.unicode() >= 0x0900 && c.unicode() <= 0x097F)
            ++devanagari;
        else if (c.isLetter())
            ++latin;
    }
    return devanagari > latin ? QStringLiteral("hi") : QStringLiteral("en");
}
