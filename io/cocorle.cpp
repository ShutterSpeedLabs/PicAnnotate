#include "cocorle.h"

#include <QJsonArray>

#include <algorithm>

namespace {

// Larger than any image that has masks (about 22000 x 22000). A file can claim a size of
// billions in a few characters, and the memory for it would be asked for at once.
constexpr qint64 kMostPixels = 500000000;

} // namespace

namespace CocoRle {

QVector<quint32> decodeCounts(const QJsonValue &counts, bool *ok)
{
    *ok = false;
    QVector<quint32> runs;

    if (counts.isArray()) {
        const QJsonArray array = counts.toArray();
        runs.reserve(array.size());
        for (const QJsonValue &value : array) {
            const double run = value.toDouble(-1.0);
            if (run < 0.0 || run > kMostPixels)
                return {};
            runs.append(static_cast<quint32>(run));
        }
        *ok = true;
        return runs;
    }

    if (!counts.isString())
        return {};

    // pycocotools rleFrString: little-endian groups of five bits, bit 0x20
    // meaning "more follows", the top bit of the last group the sign, and every
    // run from the third on stored as the difference from the run two before.
    const QByteArray text = counts.toString().toLatin1();
    int p = 0;
    while (p < text.size()) {
        qint64 x = 0;
        int k = 0;
        bool more = true;
        while (more) {
            if (p >= text.size() || k > 11)
                return {};
            const int c = static_cast<unsigned char>(text.at(p)) - 48;
            if (c < 0 || c > 63)
                return {};
            x |= static_cast<qint64>(c & 0x1f) << (5 * k);
            more = (c & 0x20) != 0;
            ++p;
            ++k;
            if (!more && (c & 0x10))
                x |= -(static_cast<qint64>(1) << (5 * k));
        }
        if (runs.size() > 2)
            x += runs.at(runs.size() - 2);
        if (x < 0 || x > kMostPixels)
            return {};
        runs.append(static_cast<quint32>(x));
    }
    *ok = true;
    return runs;
}

QString encodeCompressed(const QVector<quint32> &runs)
{
    QByteArray text;
    for (int i = 0; i < runs.size(); ++i) {
        qint64 x = runs.at(i);
        if (i > 2)
            x -= runs.at(i - 2);
        bool more = true;
        while (more) {
            int c = static_cast<int>(x & 0x1f);
            x >>= 5;   // arithmetic: keeps the sign of a negative delta
            more = (c & 0x10) ? x != -1 : x != 0;
            if (more)
                c |= 0x20;
            text.append(static_cast<char>(c + 48));
        }
    }
    return QString::fromLatin1(text);
}

QByteArray toMask(const QVector<quint32> &runs, int width, int height, bool *ok)
{
    *ok = false;
    if (width <= 0 || height <= 0)
        return {};

    const qint64 total = qint64(width) * height;
    qint64 covered = 0;
    for (quint32 run : runs)
        covered += run;
    if (total > kMostPixels || covered != total)
        return {};
    QByteArray mask(total, '\0');
    qint64 position = 0;
    bool foreground = false;
    for (quint32 run : runs) {
        if (position + run > total)
            return {};
        if (foreground) {
            for (qint64 k = position; k < position + run; ++k) {
                // Column-major index k is row k % height of column k / height.
                const qint64 row = k % height;
                const qint64 column = k / height;
                mask[row * width + column] = 1;
            }
        }
        position += run;
        foreground = !foreground;
    }
    if (position != total)
        return {};
    *ok = true;
    return mask;
}

QByteArray toCrop(const QVector<quint32> &runs, int width, int height, QRect *part, bool *ok)
{
    *ok = false;
    *part = QRect();
    if (width <= 0 || height <= 0)
        return {};
    const qint64 total = qint64(width) * height;
    qint64 position = 0;
    qint64 first = -1, last = -1;
    int top = height, bottom = -1;
    for (int i = 0; i < runs.size(); ++i) {
        const qint64 end = position + runs.at(i);
        if (i % 2 == 1 && end > position) {
            first = first < 0 ? position : first;
            last = end - 1;
            if (position / height != last / height) {      // over the end of a column
                top = 0;
                bottom = height - 1;
            } else {
                top = std::min(top, int(position % height));
                bottom = std::max(bottom, int(last % height));
            }
        }
        position = end;
    }
    if (total > kMostPixels || position != total)
        return {};
    *ok = true;
    if (first < 0)
        return {};
    *part = QRect(QPoint(int(first / height), top), QPoint(int(last / height), bottom));
    QByteArray mask(qsizetype(part->width()) * part->height(), '\0');
    char *pixels = mask.data();
    position = 0;
    for (int i = 0; i < runs.size(); ++i) {
        const qint64 end = position + runs.at(i);
        for (qint64 k = position; i % 2 == 1 && k < end; ++k)
            pixels[(k % height - top) * part->width() + (k / height - part->left())] = 1;
        position = end;
    }
    return mask;
}

QVector<quint32> fromMask(const QByteArray &mask, int width, int height)
{
    QVector<quint32> runs;
    if (width <= 0 || height <= 0 || mask.size() != qint64(width) * height)
        return runs;

    char current = 0;
    quint32 run = 0;
    for (int column = 0; column < width; ++column) {
        for (int row = 0; row < height; ++row) {
            const char value = mask.at(row * width + column) ? 1 : 0;
            if (value != current) {
                runs.append(run);
                run = 0;
                current = value;
            }
            ++run;
        }
    }
    runs.append(run);
    return runs;
}

} // namespace CocoRle
