#ifndef VIDEOTIMES_H
#define VIDEOTIMES_H

#include <QString>

#include <optional>

// What a video file says itself about the times of its frames, without decoding any.
namespace VideoTimes {

struct Even
{
    double frameMs = 0.0;   // from one frame to the next
    int frames = 0;
};

// For MP4 and MOV files, whose table of times is short and exact: the distance of the frames
// when all are equally far apart, as cameras and most programs write them. Nothing when they
// are not, as in videos of many phones, or when the file does not say.
std::optional<Even> evenFrames(const QString &path);

} // namespace VideoTimes

#endif // VIDEOTIMES_H
