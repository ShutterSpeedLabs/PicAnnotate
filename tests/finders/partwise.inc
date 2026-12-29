// Large photos looked at in parts.
#include "ai/partwise.h"

#include <QPolygonF>
#include <QRegion>

// A stand-in for a detector: it finds bright squares, but only what is still eight pixels wide
// when the picture is as small as what a model sees.
struct SquareFinder : Detector
{
    int looked = 0;
    void setProvider(ExecutionProvider) override {}
    ExecutionProvider activeProvider() const override { return ExecutionProvider::Cpu; }
    bool load(const ModelSpec &, const QString &, const QStringList &, QString *) override { return true; }
    QVector<Detection> detect(const cv::Mat &image, const DetectorOptions &, QString *) override
    {
        ++looked;
        cv::Mat gray, labels, stats, middles;
        cv::cvtColor(image, gray, cv::COLOR_BGR2GRAY);
        const int count = cv::connectedComponentsWithStats(gray > 128, labels, stats, middles);
        const double smaller = 640.0 / std::max(image.cols, image.rows);
        QVector<Detection> found;
        for (int i = 1; i < count; ++i) {
            Detection one;
            one.box = QRectF(stats.at<int>(i, cv::CC_STAT_LEFT), stats.at<int>(i, cv::CC_STAT_TOP), stats.at<int>(i, cv::CC_STAT_WIDTH), stats.at<int>(i, cv::CC_STAT_HEIGHT));
            one.classIndex = 0;
            one.score = float(std::min(0.95, 0.5 + one.box.width() / 2000.0));
            one.polygon = {one.box.topLeft(), one.box.topRight(), one.box.bottomRight()};
            if (std::min(one.box.width(), one.box.height()) * smaller >= 8.0)
                found.append(one);
        }
        return found;
    }
};

static void testPartwise()
{
    std::printf("-- large photos looked at in parts\n");
    const QSize input(640, 640), large(4000, 3000);
    CHECK(Partwise::partsOf({640, 480}, input).isEmpty() && Partwise::partsOf({900, 900}, input).isEmpty());
    CHECK(Partwise::partsOf({1920, 1080}, input).size() == 4 && Partwise::partsOf(large, input).size() == 6);
    CHECK(Partwise::partsOf({6000, 700}, input).size() == 3 && Partwise::partsOf({9000, 9000}, input).size() == 9);
    for (const QSize &size : {QSize(1921, 1081), large, QSize(6000, 700), QSize(9000, 9000)}) {
        QRegion covered;
        for (const QRect &part : Partwise::partsOf(size, input))
            covered += part;
        CHECK(covered == QRegion(QRect(QPoint(0, 0), size)));
    }
    cv::Mat photo(large.height(), large.width(), CV_8UC3, cv::Scalar(20, 20, 20));
    // Four small ones, two of them in corners and one in the middle where parts meet, a large one
    // that no part has whole, a middling one, and one that is too small for the parts as well.
    const QVector<QRect> squares{{100, 100, 30, 30}, {3900, 2900, 30, 30}, {1980, 1490, 32, 32}, {1500, 400, 1300, 900}, {700, 2000, 200, 200}, {3000, 100, 12, 12}};
    for (const QRect &s : squares)
        cv::rectangle(photo, cv::Rect(s.x(), s.y(), s.width(), s.height()), cv::Scalar(250, 250, 250), cv::FILLED);
    SquareFinder finder;
    QString error;
    const DetectorOptions options;
    const int alone = int(finder.detect(photo, options, &error).size());
    finder.looked = 0;
    const QVector<Detection> found = Partwise::detect(&finder, input, photo, options, &error);
    std::printf("   %d of %d as a whole, %d in parts\n", alone, int(squares.size()), int(found.size()));
    CHECK(alone == 2 && finder.looked == 7 && found.size() == squares.size() - 1);
    for (const QRect &s : squares) {
        const auto same = [&](const Detection &d) { return iou(d.box, QRectF(s)) > 0.9 && iou(QPolygonF(d.polygon).boundingRect(), QRectF(s)) > 0.9; };
        CHECK(std::count_if(found.cbegin(), found.cend(), same) == (s.width() < 20 ? 0 : 1));
    }
    // Two of a class that lie close together both stay; a piece that an edge has cut off does not.
    Detection a, b;
    a.box = QRectF(100, 100, 100, 200);
    b.box = QRectF(160, 100, 100, 200);
    a.classIndex = b.classIndex = 1;
    a.score = 0.9f;
    b.score = 0.8f;
    CHECK(Partwise::merged({{a, false}, {b, false}}, 300).size() == 2 && Partwise::merged({{a, false}, {b, false}}, 1).size() == 1);
    b.box = QRectF(110, 110, 60, 100);
    CHECK(Partwise::merged({{a, false}, {b, true}}, 300).size() == 1 && Partwise::merged({{a, false}, {b, false}}, 300).size() == 2);
    b.classIndex = 2;
    CHECK(Partwise::merged({{a, false}, {b, true}}, 300).size() == 2);
}
