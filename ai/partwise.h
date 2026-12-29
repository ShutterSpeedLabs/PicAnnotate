#ifndef PARTWISE_H
#define PARTWISE_H

#include "detector.h"

// Small things in large photos. A detector sees a photo of 4000 pixels as one of 640: what is 20
// pixels wide there is 3 for it. Here it looks at the whole photo and then at parts of it that
// overlap, and what is found twice counts once.
namespace Partwise {

// The parts to look at besides the whole; none when the photo is hardly larger than what the
// model sees. Two or three across and down, for a photo that is long and narrow fewer one way.
QVector<QRect> partsOf(const QSize &image, const QSize &input);

QVector<Detection> detect(Detector *detector, const QSize &input, const cv::Mat &image, const DetectorOptions &options, QString *error);

// Found on the whole and on parts, in the image's own pixels. `cut` says which of them end at
// an edge of a part that is not one of the photo: there may be more of them.
struct Found
{
    Detection detection;
    bool cut = false;
};
QVector<Detection> merged(QVector<Found> found, int most);

} // namespace Partwise

#endif // PARTWISE_H
