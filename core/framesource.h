#ifndef FRAMESOURCE_H
#define FRAMESOURCE_H

#include <QImage>
#include <QSize>
#include <QString>

class FrameSource
{
public:
    virtual ~FrameSource() = default;

    virtual int frameCount() const = 0;
    virtual QImage frameAt(int index) const = 0;
    virtual QString frameLabel(int index) const = 0;

    // Frame dimensions without paying for a full decode where the source can
    // answer more cheaply. The default falls back to decoding.
    virtual QSize frameSize(int index) const { return frameAt(index).size(); }

    // Absolute path of the file backing a frame, or an empty string when frames
    // do not map to individual files (e.g. video). Exporters use it to copy
    // images instead of re-encoding them.
    virtual QString framePath(int index) const { Q_UNUSED(index); return QString(); }

    // Whether several threads may read frames at once. A video has one reader with a position;
    // the files of a folder do not know of each other.
    virtual bool readsSideBySide() const { return false; }

    // Whether frameAt(index) can answer. Which picture of a video is number N is
    // only certain once the file has been read up to there; until then frameAt()
    // gives nothing rather than a picture that may be another frame's.
    virtual bool isReady(int index) const { Q_UNUSED(index); return true; }
    // How many frames have been read for that so far.
    virtual int readCount() const { return frameCount(); }

    // A video file can be wrong about how many frames it has. Once it has been
    // read through, this corrects frameCount(); false until then. It does not
    // happen by itself, because lists in the window go by the count.
    virtual bool takeExactCount() { return true; }
    // What the file says, whatever was found out since.
    virtual int statedFrameCount() const { return frameCount(); }

    // Native playback rate in frames per second, or 0 if the source has no
    // inherent rate (e.g. an image folder).
    virtual double frameRate() const { return 0.0; }
};

#endif // FRAMESOURCE_H
