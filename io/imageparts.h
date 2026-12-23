#ifndef IMAGEPARTS_H
#define IMAGEPARTS_H

#include "vlmmodels.h"

#include <QRect>
#include <QSet>
#include <QVector>

// Parts of an image as training images of their own. A vision-language model gets
// every image at one size, so that a person far away becomes smaller than anything
// it can see. In a part of the image, enlarged to the same size, it can.
namespace ImageParts {

// Narrower than this many of the model's tokens, an object cannot be seen. The
// dataset check counts by it too.
inline constexpr double kLeastTokens = 1.5;

struct Cut
{
    QVector<QRect> areas;     // in pixels, overlapping a little; their edges avoid the objects
    QSet<int> seen;           // of the objects too small in the whole image, by index: large enough in a part,
                              // and of a class that is listed there
};

// The fewest parts in which the objects of `frame` that are too small for `model`
// at `size` are large enough, at most `most` across and down. Only parts with such an
// object are returned; none when there is none, or when parts would not help.
Cut cutFor(const Vlm::Frame &frame, VlmModel model, int size, int most);

// What `frame` holds inside `area`. An object that is mostly inside is cut at the
// edge. Where less of it is inside, nobody can say whether it should be named, so a
// crowd region takes its place and no list of its class is made from this part.
// Texts about the image and phrases ("the car on the left") do not carry over.
Vlm::Frame inside(const Vlm::Frame &frame, const QRect &area);

} // namespace ImageParts

#endif // IMAGEPARTS_H
