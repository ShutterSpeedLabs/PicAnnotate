#include "videotimes.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QFile>
#include <QVector>
#include <QtEndian>

#include <climits>

namespace {

// Hours of video take some megabytes; more is no table that is worth reading here.
constexpr qint64 kLargestTable = 256 << 20;

quint32 number(QByteArrayView bytes, qsizetype at)
{
    return at >= 0 && at + 4 <= bytes.size() ? qFromBigEndian<quint32>(bytes.data() + at) : 0;
}

// The file is made of boxes within boxes: the size, four letters, the content.
QVector<QByteArrayView> boxes(QByteArrayView in, const char *name)
{
    QVector<QByteArrayView> found;
    for (qsizetype at = 0; at + 8 <= in.size();) {
        qint64 size = number(in, at);
        qsizetype head = 8;
        if (size == 1 && at + 16 <= in.size()) {
            size = qint64(qFromBigEndian<quint64>(in.data() + at + 8));
            head = 16;
        } else if (size == 0) {
            size = in.size() - at;
        }
        if (size < head || size > in.size() - at)
            break;
        if (in.sliced(at + 4, 4) == QByteArrayView(name, 4))
            found.append(in.sliced(at + head, size - head));
        at += size;
    }
    return found;
}

QByteArrayView box(QByteArrayView in, const char *name)
{
    return boxes(in, name).value(0);
}

// The box "moov", which holds the tables; it can stand at either end of the file.
QByteArray tables(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    for (qint64 at = 0; at + 8 <= file.size();) {
        if (!file.seek(at))
            return {};
        const QByteArray head = file.read(16);
        qint64 size = number(head, 0);
        qint64 skip = 8;
        if (size == 1 && head.size() == 16) {
            size = qint64(qFromBigEndian<quint64>(head.constData() + 8));
            skip = 16;
        } else if (size == 0) {
            size = file.size() - at;
        }
        if (size < skip || size > file.size() - at)
            return {};
        if (head.mid(4, 4) == "moov")
            return size <= kLargestTable && file.seek(at + skip) ? file.read(size - skip) : QByteArray();
        at += size;
    }
    return {};
}

} // namespace

std::optional<VideoTimes::Even> VideoTimes::evenFrames(const QString &path)
{
    const QByteArray moov = tables(path);
    // Written piece by piece: the times are spread over the file.
    if (moov.isEmpty() || !box(moov, "mvex").isEmpty())
        return std::nullopt;
    std::optional<Even> found;
    for (const QByteArrayView track : boxes(moov, "trak")) {
        const QByteArrayView media = box(track, "mdia");
        const QByteArrayView handler = box(media, "hdlr");
        if (handler.size() < 12 || handler.sliced(8, 4) != QByteArrayView("vide", 4))
            continue;
        // Two videos, or one that is put together from several stretches.
        if (found || number(box(box(track, "edts"), "elst"), 4) > 1)
            return std::nullopt;

        const QByteArrayView header = box(media, "mdhd");
        const double ticks = number(header, !header.isEmpty() && header.at(0) == 1 ? 20 : 12);     // a second
        const QByteArrayView table = box(box(media, "minf"), "stbl");
        const QByteArrayView times = box(table, "stts");
        const quint32 entries = number(times, 4);
        if (ticks <= 0.0 || entries == 0 || times.size() < 8 + 8 * qint64(entries))
            return std::nullopt;
        const quint32 step = number(times, 12);
        qint64 frames = 0;
        for (quint32 i = 0; i < entries; ++i) {
            const quint32 count = number(times, 8 + 8 * qsizetype(i));
            // How long the very last frame stays does not matter.
            if (number(times, 12 + 8 * qsizetype(i)) != step && !(i + 1 == entries && count == 1))
                return std::nullopt;
            frames += count;
        }
        // Frames are stored in another order than they are shown in. Each is moved by whole steps
        // then, and all by the same rest.
        const QByteArrayView moves = box(table, "ctts");
        const quint32 moved = number(moves, 4);
        if (step == 0 || frames > INT_MAX || (moved > 0 && moves.size() < 8 + 8 * qint64(moved)))
            return std::nullopt;
        const auto restOf = [&](quint32 i) {
            const qint64 by = qint32(number(moves, 12 + 8 * qsizetype(i)));
            return (by % qint64(step) + step) % step;
        };
        for (quint32 i = 1; i < moved; ++i) {
            if (restOf(i) != restOf(0))
                return std::nullopt;
        }
        found = Even{1000.0 * step / ticks, int(frames)};
    }
    return found;
}
