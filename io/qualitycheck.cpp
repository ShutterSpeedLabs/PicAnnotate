#include "qualitycheck.h"

#include "../remote/remotedisk.h"
#include "../remote/remotework.h"

#include "parallelfor.h"

#include "../core/project.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QSaveFile>
#include <QStandardPaths>
#include <QtAlgorithms>
#include <QtEndian>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>

namespace QualityCheck {

namespace {

constexpr int kLookedAt = 640;            // the longer side; models see little more
constexpr quint32 kMagic = 0x50415143;    // "PAQC"
constexpr quint32 kVersion = 1;

QString tr(const char *text)
{
    return QCoreApplication::translate("QualityCheck", text);
}

QString counted(qsizetype n, const char *one, const char *many)
{
    return n == 1 ? tr(one) : tr(many).arg(n);
}

QString percent(double share)
{
    return QStringLiteral("%1 %").arg(share * 100.0, 0, 'f', share < 0.1 ? 1 : 0);
}

double medianOf(QVector<double> values)
{
    if (values.isEmpty())
        return 0.0;
    const auto middle = values.begin() + values.size() / 2;
    std::nth_element(values.begin(), middle, values.end());
    return *middle;
}

// What usual means for some values: their median, and how far they usually are from it.
// Unlike mean and deviation it is not moved by the odd ones that are looked for.
struct Usual
{
    double middle = 0.0;
    double spread = 0.0;

    static Usual of(const QVector<double> &values)
    {
        Usual usual;
        usual.middle = medianOf(values);
        QVector<double> away;
        away.reserve(values.size());
        for (double value : values)
            away.append(std::abs(value - usual.middle));
        usual.spread = 1.4826 * medianOf(away);
        return usual;
    }
};

// A JPEG or PNG file that ends before its image does. Decoders fill the rest with grey and
// say nothing.
bool endsTooEarly(const QByteArray &bytes)
{
    if (bytes.startsWith("\xFF\xD8")) {
        // The end mark after the last scan; a preview inside the file has one of its own.
        const qsizetype scan = bytes.lastIndexOf(QByteArrayView("\xFF\xDA", 2));
        return scan < 0 || bytes.indexOf(QByteArrayView("\xFF\xD9", 2), scan) < 0;
    }
    if (bytes.startsWith("\x89PNG"))
        return bytes.lastIndexOf("IEND") < 0;
    return false;
}

double overlap(const QRectF &a, const QRectF &b)
{
    const QRectF both = a.intersected(b);
    const double shared = both.width() * both.height();
    const double all = a.width() * a.height() + b.width() * b.height() - shared;
    return all > 0.0 ? shared / all : 0.0;
}

double cross(const QPointF &a, const QPointF &b, const QPointF &c)
{
    return (b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x());
}

bool samePlaces(const QVector<AnnoShape> &a, const QVector<AnnoShape> &b)
{
    if (a.size() != b.size())
        return false;
    QVector<bool> taken(b.size(), false);
    for (const AnnoShape &one : a) {
        bool found = false;
        for (int i = 0; i < b.size() && !found; ++i) {
            if (!taken[i] && b.at(i).labelId() == one.labelId() && overlap(one.boundingRect(), b.at(i).boundingRect()) > 0.5)
                found = taken[i] = true;
        }
        if (!found)
            return false;
    }
    return true;
}

} // namespace

// ---- images -----------------------------------------------------------------------------

float blurOf(const QVector<float> &grey, int width, int height)
{
    if (width < 12 || height < 12 || grey.size() < qsizetype(width) * height)
        return 0.0f;
    // Blurring a sharp image changes how much neighbours differ a lot; blurring one that is
    // blurred already hardly changes it. Flat areas count for nothing either way, so what
    // the image shows matters little.
    const auto along = [&](int count, int length, qsizetype step, qsizetype line) {
        double all = 0.0;
        double lost = 0.0;
        QVector<float> smooth(length);
        for (int l = 0; l < count; ++l) {
            const float *row = grey.constData() + l * line;
            double sum = 0.0;
            for (int i = 0; i < length; ++i) {
                sum += double(row[i * step]);
                if (i >= 9)
                    sum -= double(row[(i - 9) * step]);
                if (i >= 8)
                    smooth[i - 4] = float(sum / 9.0);
            }
            for (int i = 5; i < length - 4; ++i) {
                const double before = std::abs(double(row[i * step]) - double(row[(i - 1) * step]));
                const double after = std::abs(double(smooth[i]) - double(smooth[i - 1]));
                all += before;
                lost += std::max(0.0, before - after);
            }
        }
        return all > 0.0 ? (all - lost) / all : 0.0;
    };
    return float(std::max(along(height, width, 1, width), along(width, height, width, 1)));
}

Measures measureImage(const QImage &image)
{
    Measures m;
    if (image.isNull())
        return m;
    m.readable = true;
    m.size = image.size();
    const QImage small = std::max(image.width(), image.height()) > kLookedAt
                             ? image.scaled(kLookedAt, kLookedAt, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                             : image;
    const int width = small.width();
    const int height = small.height();
    QVector<float> grey(qsizetype(width) * height);
    if (small.format() == QImage::Format_Grayscale16) {
        for (int y = 0; y < height; ++y) {
            const auto *line = reinterpret_cast<const quint16 *>(small.constScanLine(y));
            for (int x = 0; x < width; ++x)
                grey[qsizetype(y) * width + x] = float(line[x]) / 257.0f;
        }
    } else {
        const QImage bytes = small.convertToFormat(QImage::Format_Grayscale8);
        for (int y = 0; y < height; ++y) {
            const uchar *line = bytes.constScanLine(y);
            for (int x = 0; x < width; ++x)
                grey[qsizetype(y) * width + x] = float(line[x]);
        }
        if (!small.isGrayscale()) {
            const QImage rgb = small.convertToFormat(QImage::Format_RGB32);
            int coloured = 0;
            int looked = 0;
            for (int y = 0; y < height; y += 4) {
                const auto *line = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
                for (int x = 0; x < width; x += 4, ++looked) {
                    const auto [least, most] = std::minmax({qRed(line[x]), qGreen(line[x]), qBlue(line[x])});
                    coloured += most - least > 24 ? 1 : 0;
                }
            }
            m.colour = coloured * 50 > looked;
        }
    }
    m.blur = blurOf(grey, width, height);

    // Spots of 3 x 3: one hot pixel is no object.
    float least = 1e9f;
    float most = -1e9f;
    for (int y = 1; y + 1 < height; y += 2) {
        for (int x = 1; x + 1 < width; x += 2) {
            float sum = 0.0f;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx)
                    sum += grey[qsizetype(y + dy) * width + x + dx];
            }
            least = std::min(least, sum / 9.0f);
            most = std::max(most, sum / 9.0f);
        }
    }
    m.range = most > least ? most - least : 0.0f;
    m.burnt = float(std::count_if(grey.begin(), grey.end(), [](float v) { return v >= 250.0f; })) / float(grey.size());
    const auto at = [&grey](double share) {
        const auto place = grey.begin() + qsizetype(share * double(grey.size() - 1));
        std::nth_element(grey.begin(), place, grey.end());
        return *place;
    };
    m.dark = at(0.05);
    m.middle = at(0.5);
    m.bright = at(0.95);
    m.like = ImageLikeness::ofImage(small);
    return m;
}

QDataStream &operator<<(QDataStream &stream, const Measures &m)
{
    stream << m.readable << m.cutOff << m.size << m.blur << m.dark << m.middle << m.bright << m.range << m.burnt << m.colour << m.content
           << m.like.gradient << m.like.mean << m.like.flat << m.like.valid;
    stream.writeRawData(reinterpret_cast<const char *>(m.like.tones.data()), int(m.like.tones.size()));
    return stream;
}

QDataStream &operator>>(QDataStream &stream, Measures &m)
{
    stream >> m.readable >> m.cutOff >> m.size >> m.blur >> m.dark >> m.middle >> m.bright >> m.range >> m.burnt >> m.colour >> m.content
        >> m.like.gradient >> m.like.mean >> m.like.flat >> m.like.valid;
    if (stream.readRawData(reinterpret_cast<char *>(m.like.tones.data()), int(m.like.tones.size())) != int(m.like.tones.size()))
        stream.setStatus(QDataStream::ReadPastEnd);
    return stream;
}

QByteArray packed(const Measures &measures)
{
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    stream.setVersion(QDataStream::Qt_6_0);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
    stream << measures;
    return bytes;
}

Measures unpacked(const QByteArray &bytes)
{
    QDataStream stream(bytes);
    stream.setVersion(QDataStream::Qt_6_0);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
    Measures measures;
    stream >> measures;
    return stream.status() == QDataStream::Ok ? measures : Measures();
}

Measures measureFile(const QString &path)
{
    if (RemoteDisk::isRemote(path))
        return RemoteWork::measure(path);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QByteArray bytes = file.readAll();
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    reader.setAutoTransform(true);
    const QSize full = reader.size();
    // JPEG decodes straight to a small size, many times faster than in full.
    if (full.isValid() && std::max(full.width(), full.height()) > 2 * kLookedAt)
        reader.setScaledSize(full.scaled(kLookedAt, kLookedAt, Qt::KeepAspectRatio));
    const QImage image = reader.read();
    Measures m = measureImage(image);
    if (!m.readable)
        return m;
    if (full.isValid())
        m.size = reader.transformation() & QImageIOHandler::TransformationRotate90 ? full.transposed() : full;
    m.cutOff = endsTooEarly(bytes);
    const QByteArray hash = QCryptographicHash::hash(bytes, QCryptographicHash::Md5);
    m.content = qFromLittleEndian<quint64>(hash.constData());
    return m;
}

bool crossesItself(const QVector<QPointF> &outline)
{
    const qsizetype n = outline.size();
    // Every edge against every other one: outlines of thousands of points come from masks,
    // which do not cross themselves.
    if (n < 4 || n > 600)
        return false;
    for (qsizetype i = 0; i < n; ++i) {
        const QPointF &a = outline.at(i);
        const QPointF &b = outline.at((i + 1) % n);
        for (qsizetype j = i + 2; j < n; ++j) {
            if (i == 0 && j == n - 1)
                continue;
            const QPointF &c = outline.at(j);
            const QPointF &d = outline.at((j + 1) % n);
            if (cross(a, b, c) * cross(a, b, d) < 0.0 && cross(c, d, a) * cross(c, d, b) < 0.0)
                return true;
        }
    }
    return false;
}

QList<int> framesToRead(const Project &project)
{
    QList<int> frames;
    if (!project.isVideoSource()) {
        for (int frame = 0; frame < project.frameCount(); ++frame)
            frames.append(frame);
        return frames;
    }
    const int step = std::max(1, int(std::lround(project.frameRate())));
    QSet<int> chosen;
    for (int frame = 0; frame < project.frameCount(); frame += step)
        chosen.insert(frame);
    const QMap<int, FrameAnnotations> &stored = project.storedFrames();
    for (auto it = stored.constBegin(); it != stored.constEnd(); ++it) {
        if (it->hasContent())
            chosen.insert(it.key());
    }
    frames = chosen.values();
    std::sort(frames.begin(), frames.end());
    return frames;
}

QString keyOf(const Project &project, const QString &findingId, const Item &item)
{
    // By name: the number of an image changes when others are added.
    return QStringList{findingId, project.frameLabel(item.frame), item.shape}.join(QLatin1Char('|'));
}

QList<int> Finding::frames() const
{
    QList<int> list;
    QSet<int> seen;
    for (const Item &item : items) {
        if (item.frame >= 0 && !seen.contains(item.frame)) {
            seen.insert(item.frame);
            list.append(item.frame);
        }
    }
    return list;
}

const Finding *Result::find(const QString &id) const
{
    for (const Finding &finding : findings) {
        if (finding.id == id)
            return &finding;
    }
    return nullptr;
}

QHash<int, QSet<QString>> Result::byFrame() const
{
    QHash<int, QSet<QString>> out;
    for (const Finding &finding : findings) {
        for (const Item &item : finding.items) {
            if (item.frame >= 0)
                out[item.frame].insert(finding.id);
        }
    }
    return out;
}

// ---- the check --------------------------------------------------------------------------

namespace {

class Checker
{
public:
    Checker(const Project &project, const Options &options, QHash<int, Measures> known)
        : m_project(project)
        , m_options(options)
        , m_strict(std::clamp(options.strictness, 0.1, 10.0))
    {
        m_result.measures = std::move(known);
    }

    Result run()
    {
        if (m_options.images) {
            if (!measure())
                return m_result;
            files();
            looks();
            if (!repeats())
                return m_result;
        }
        if (m_options.labels) {
            labels();
            classes();
            tracks();
        }
        const QSet<QString> settled = m_project.notes().settled;
        for (Finding &finding : m_result.findings) {
            if (settled.isEmpty())
                break;
            const qsizetype before = finding.items.size();
            finding.items.removeIf([&](const Item &item) { return settled.contains(keyOf(m_project, finding.id, item)); });
            if (finding.items.size() != before)
                finding.title = tr("%1 (%2 more were found right)").arg(finding.title).arg(before - finding.items.size());
        }
        m_result.findings.removeIf([](const Finding &finding) { return finding.items.isEmpty() && finding.level != Level::Note; });
        std::stable_sort(m_result.findings.begin(), m_result.findings.end(),
                         [](const Finding &a, const Finding &b) { return a.level < b.level; });
        m_result.finished = true;
        return m_result;
    }

private:
    bool goOn(int done, int total) const { return !m_options.progress || m_options.progress(done, total); }

    void add(const char *id, Level level, const QString &title, const QString &detail, const QVector<Item> &items, bool images = false)
    {
        if (items.isEmpty() && level != Level::Note)
            return;
        m_result.findings.append({QString::fromLatin1(id), level, title, detail, items, images});
    }

    bool measure()
    {
        m_frames = framesToRead(m_project);
        QList<int> missing;
        for (int frame : std::as_const(m_frames)) {
            if (!m_result.measures.contains(frame))
                missing.append(frame);
        }
        const int total = int(missing.size());
        if (m_project.isVideoSource()) {
            // One after the other: a video is read in its order.
            for (int i = 0; i < total; ++i) {
                if (!goOn(i, total))
                    return false;
                m_result.measures.insert(missing.at(i), measureImage(m_project.frameAt(missing.at(i))));
            }
        } else {
            std::vector<Measures> measured(static_cast<size_t>(total));
            QStringList paths;
            for (int frame : std::as_const(missing))
                paths.append(m_project.framePath(frame));
            std::vector<char> done(static_cast<size_t>(total), 0);
            // Once the computer with the images is away for good, the others need not wait for it.
            std::atomic_bool away{false};
            const bool all = parallelFor(total, [&](int i) {
                if (away)
                    return;
                measured[size_t(i)] = measureFile(paths.at(i));
                if (measured[size_t(i)].unanswered)
                    away = true;
                else
                    done[size_t(i)] = 1;
            }, m_options.progress);
            // What was read before a stop is kept too.
            for (int i = 0; i < total; ++i) {
                if (done[size_t(i)])
                    m_result.measures.insert(missing.at(i), measured[size_t(i)]);
            }
            if (!all)
                return false;
        }
        // Nothing is said about images that nobody has looked at, but that they are missing.
        const qsizetype wanted = m_frames.size();
        m_frames.removeIf([this](int frame) { return !m_result.measures.contains(frame); });
        if (const qsizetype left = wanted - m_frames.size(); left > 0)
            add("not_looked_at", Level::Note, counted(left, "1 image was not looked at", "%1 images were not looked at"),
                tr("The connection to the computer that they lie on was lost. Check again when it is back; what was measured already is kept."), {});
        m_result.images = int(m_frames.size());
        // What is left out already needs no finding.
        m_frames.removeIf([this](int frame) { return m_project.annotationsAt(frame).isLeftOut(); });
        return true;
    }

    const Measures &of(int frame) const { return *m_result.measures.constFind(frame); }

    void files()
    {
        QVector<Item> unreadable, cut;
        QHash<quint64, QVector<int>> sizes;
        for (int frame : std::as_const(m_frames)) {
            const Measures &m = of(frame);
            if (!m.readable)
                unreadable.append({frame, {}, -1, {}, tr("cannot be opened")});
            else if (m.cutOff)
                cut.append({frame, {}, -1, {}, tr("ends too early")});
            if (m.readable)
                sizes[(quint64(m.size.width()) << 32) | quint32(m.size.height())].append(frame);
        }
        add("unreadable", Level::Problem, counted(unreadable.size(), "1 image cannot be opened", "%1 images cannot be opened"),
            tr("Training stops at such a file, or skips it without a word. Leave it out, or put a whole copy in its place."), unreadable, true);
        add("cut_off", Level::Problem, counted(cut.size(), "1 image file is cut off", "%1 image files are cut off"),
            tr("The file ends before the image does, as after a copy that was stopped. The rest shows as grey."), cut, true);

        // A size that hardly any other image has. Where every image has its own, as with
        // photographs from the web, that says nothing.
        qsizetype most = 0;
        quint64 usual = 0;
        for (auto it = sizes.constBegin(); it != sizes.constEnd(); ++it) {
            if (it->size() > most) {
                most = it->size();
                usual = it.key();
            }
        }
        const QSize usualSize(int(usual >> 32), int(usual & 0xffffffffu));
        QVector<Item> odd, tiny;
        for (auto it = sizes.constBegin(); it != sizes.constEnd(); ++it) {
            const QSize size(int(it.key() >> 32), int(it.key() & 0xffffffffu));
            const QString note = QStringLiteral("%1 x %2").arg(size.width()).arg(size.height());
            const double shape = double(size.width()) / size.height() * usualSize.height() / usualSize.width();
            const double pixels = double(size.width()) * size.height() / (double(usualSize.width()) * usualSize.height());
            for (int frame : *it) {
                if (std::min(size.width(), size.height()) < 48)
                    tiny.append({frame, {}, -1, {}, note});
                else if (it.key() != usual && most * 10 > m_frames.size() * 8 && (shape > 1.1 || shape < 0.9 || pixels > 4.0 || pixels < 0.25))
                    odd.append({frame, {}, -1, {}, note});
            }
        }
        byFrame(&odd);
        byFrame(&tiny);
        add("tiny_images", Level::Problem, counted(tiny.size(), "1 image is tiny", "%1 images are tiny"),
            tr("Less than 48 pixels wide or high: often a preview that was saved instead of the image."), tiny, true);
        add("odd_size", Level::Advice, counted(odd.size(), "1 image has another size than the rest", "%1 images have another size than the rest"),
            tr("Nearly all images are %1 x %2. An odd one may come from another camera, or be a screenshot.")
                .arg(usualSize.width()).arg(usualSize.height()), odd, true);
    }

    static void byFrame(QVector<Item> *items)
    {
        std::sort(items->begin(), items->end(), [](const Item &a, const Item &b) { return a.frame < b.frame; });
    }

    // Colour and grey images apart: a dataset with both would otherwise be compared with a
    // middle that fits neither.
    void looks()
    {
        QVector<int> kinds[2];
        for (int frame : std::as_const(m_frames)) {
            if (of(frame).readable)
                kinds[of(frame).colour ? 1 : 0].append(frame);
        }
        struct Scored
        {
            double how;
            Item item;
        };
        QVector<Scored> blurred, dark, bright, flat;
        QVector<Item> empty;
        for (const QVector<int> &frames : kinds) {
            if (frames.isEmpty())
                continue;
            QVector<double> blurs, brights, darks, contrasts;
            for (int frame : frames) {
                const Measures &m = of(frame);
                if (isEmpty(m))
                    continue;
                blurs.append(m.blur);
                brights.append(m.bright);
                darks.append(m.dark);
                contrasts.append(m.contrast());
            }
            const Usual blur = Usual::of(blurs);
            const double usualBright = medianOf(brights);
            const double usualDark = medianOf(darks);
            const double usualContrast = medianOf(contrasts);
            // Few images have no "usual"; then only what would be bad anywhere is reported.
            const bool enough = blurs.size() >= 12;
            for (int frame : frames) {
                const Measures &m = of(frame);
                if (isEmpty(m)) {
                    empty.append({frame, {}, -1, {}, tr("the same everywhere")});
                    continue;
                }
                const double limit = enough ? blur.middle + std::max(3.5 * blur.spread, 0.10) / m_strict : 0.75;
                if (m.blur > std::max(limit, 0.40)) {
                    blurred.append({m.blur - limit, {frame, {}, -1, {}, tr("blur %1, usually %2")
                                                                            .arg(m.blur, 0, 'f', 2).arg(blur.middle, 0, 'f', 2)}});
                }
                if (m.bright < 50.0 * m_strict && (!enough || m.bright < 0.45 * m_strict * usualBright))
                    dark.append({50.0 - m.bright, {frame, {}, -1, {}, tr("hardly anything brighter than %1 of 255").arg(std::lround(m.bright))}});
                else if ((m.dark > 200.0 / m_strict || m.burnt > 0.5 / m_strict) && (!enough || m.dark > usualDark + 60.0 / m_strict))
                    bright.append({m.dark + 255.0 * m.burnt, {frame, {}, -1, {}, tr("%1 of it as bright as can be").arg(percent(m.burnt))}});
                else if (m.contrast() < 25.0 * m_strict && (!enough || m.contrast() < 0.25 * m_strict * usualContrast))
                    flat.append({25.0 - m.contrast(), {frame, {}, -1, {}, tr("contrast %1, usually %2")
                                                                              .arg(std::lround(m.contrast())).arg(std::lround(usualContrast))}});
            }
            if (enough && usualBright < 40.0) {
                add("all_dark", Level::Note, tr("Most images are dark"),
                    tr("Usually hardly anything on them is brighter than %1 of 255. If they come from a camera with more than 8 bits, "
                       "they were perhaps not brought to the full range when they were saved.").arg(std::lround(usualBright)), {});
            }
        }
        const auto clearest = [](QVector<Scored> list) {
            std::stable_sort(list.begin(), list.end(), [](const Scored &a, const Scored &b) { return a.how > b.how; });
            QVector<Item> items;
            for (const Scored &one : list)
                items.append(one.item);
            return items;
        };
        add("empty_images", Level::Problem, counted(empty.size(), "1 image shows nothing", "%1 images show nothing"),
            tr("It is one even area: a covered lens, or a file that was written wrongly."), empty, true);
        add("blurred", Level::Advice, counted(blurred.size(), "1 image is blurred", "%1 images are blurred"),
            tr("Compared with the other images here, the worst first. A few blurred images make a model sturdier; objects that "
               "nobody can recognize only confuse it."), clearest(blurred), true);
        add("dark_images", Level::Advice, counted(dark.size(), "1 image is too dark", "%1 images are too dark"),
            tr("Hardly anything can be seen on it, though other images here are brighter."), clearest(dark), true);
        add("bright_images", Level::Advice, counted(bright.size(), "1 image is overexposed", "%1 images are overexposed"),
            tr("Large parts are as bright as can be, and what was there is lost."), clearest(bright), true);
        add("low_contrast", Level::Advice, counted(flat.size(), "1 image has hardly any contrast", "%1 images have hardly any contrast"),
            tr("Fog, a dirty lens, or a thermal camera that was not adjusted. Compared with the other images here."), clearest(flat), true);

        const qsizetype grey = kinds[0].size();
        const qsizetype colour = kinds[1].size();
        const QVector<int> &fewer = grey < colour ? kinds[0] : kinds[1];
        if (!fewer.isEmpty() && fewer.size() * 4 < grey + colour) {
            QVector<Item> items;
            for (int frame : fewer)
                items.append({frame, {}, -1, {}, grey < colour ? tr("grey") : tr("colour")});
            add("mixed_colour", Level::Advice,
                grey < colour ? counted(items.size(), "1 image is grey, the others are in colour", "%1 images are grey, the others are in colour")
                              : counted(items.size(), "1 image is in colour, the others are grey", "%1 images are in colour, the others are grey"),
                tr("Infrared and visible images in one dataset are fine if the model is to work with both. Otherwise leave the few out."),
                items, true);
        }
    }

    static bool isEmpty(const Measures &m) { return m.range < 6.0f && m.contrast() < 4.0f; }

    bool repeats()
    {
        // The same file again.
        QHash<quint64, int> first;
        QVector<Item> copies, contradicting;
        QSet<int> isCopy;
        for (int frame : std::as_const(m_frames)) {
            const Measures &m = of(frame);
            if (!m.readable || m.content == 0)
                continue;
            const auto before = first.constFind(m.content);
            if (before == first.constEnd()) {
                first.insert(m.content, frame);
                continue;
            }
            isCopy.insert(frame);
            const QVector<AnnoShape> here = m_project.resolvedShapes(frame);
            const QVector<AnnoShape> there = m_project.resolvedShapes(*before);
            const Item item{frame, {}, *before, {}, tr("the same as %1").arg(m_project.frameLabel(*before))};
            if (samePlaces(here, there) || (here.isEmpty() && !m_project.annotationsAt(frame).boxesComplete())
                || (there.isEmpty() && !m_project.annotationsAt(*before).boxesComplete()))
                copies.append(item);
            else
                contradicting.append(item);
        }
        add("contradicting_copies", Level::Problem,
            counted(contradicting.size(), "1 image is there twice with different labels", "%1 images are there twice with different labels"),
            tr("The model is told two things about the same image. Correct one and leave the other out."), contradicting, true);
        add("copies", Level::Advice, counted(copies.size(), "1 image is there twice", "%1 images are there twice"),
            tr("A copy teaches nothing new and gives its image more weight."), copies, true);
        if (m_project.isVideoSource())
            return true;   // neighbours in a video are alike; that is what a video is

        // Almost the same image, compared with those that were kept so far.
        const DatasetSplit &split = m_project.datasetSplit();
        QVector<int> kept;
        std::vector<quint64> gradients;
        QVector<Item> alike, shared;
        const auto partOf = [&](int frame) { return split.frames.value(frame, DatasetPart::Train); };
        for (int i = 0; i < m_frames.size(); ++i) {
            if (i % 500 == 0 && !goOn(m_result.images, m_result.images))
                return false;
            const int frame = m_frames.at(i);
            const Measures &m = of(frame);
            if (!m.like.valid || m.like.flat)
                continue;
            bool reported = false;
            bool crossed = false;
            for (size_t k = 0; k < gradients.size(); ++k) {
                if (qPopulationCount(gradients[k] ^ m.like.gradient) > 10)
                    continue;
                const int other = kept.at(int(k));
                if (!ImageLikeness::nearlySame(of(other).like, m.like))
                    continue;
                if (!split.isEmpty() && !crossed && partOf(frame) != partOf(other)
                    && (partOf(frame) == DatasetPart::Train || partOf(other) == DatasetPart::Train)) {
                    const bool heldHere = partOf(frame) != DatasetPart::Train;
                    shared.append({heldHere ? frame : other, {}, heldHere ? other : frame, {},
                                   tr("like %1 in training").arg(m_project.frameLabel(heldHere ? other : frame))});
                    crossed = true;
                }
                // With its objects at other places it still teaches something. Where nobody
                // has labelled them yet, the images have to tell.
                const QVector<AnnoShape> here = m_project.resolvedShapes(frame);
                const QVector<AnnoShape> there = m_project.resolvedShapes(other);
                const bool known = !here.isEmpty() || (m_project.annotationsAt(frame).boxesComplete() && m_project.annotationsAt(other).boxesComplete());
                if (!reported && !isCopy.contains(frame) && samePlaces(here, there)
                    && (known || !ImageLikeness::somethingMoved(of(other).like, m.like))) {
                    alike.append({frame, {}, other, {}, tr("like %1").arg(m_project.frameLabel(other))});
                    reported = true;
                }
                if (reported && (crossed || split.isEmpty()))
                    break;
            }
            if (!reported) {
                kept.append(frame);
                gradients.push_back(m.like.gradient);
            }
        }
        add("shared_scenes", Level::Problem,
            counted(shared.size(), "1 validation or test image looks almost like a training image",
                    "%1 validation or test images look almost like a training image"),
            tr("The model has as good as seen them, so its score comes out too high. Hold out images from another place or time."), shared);
        add("near_copies", Level::Advice, counted(alike.size(), "1 image hardly differs from another", "%1 images hardly differ from another"),
            tr("Also with the same objects at the same places, as neighbours in a video. Training takes longer for nothing; every fifth "
               "or tenth of them is enough."), alike, true);
        return true;
    }

    // ---- labels ---------------------------------------------------------------------------

    void labels()
    {
        struct Seen
        {
            int frame;
            QString ref;
            double area;
            double shape;
            bool atEdge;
        };
        QHash<int, QVector<Seen>> byClass;
        QVector<Item> outside, sizeless, tiny, twice, twoClasses, crossed, unfinished;
        QHash<int, QHash<QString, QVector<Item>>> emptyFields;
        QHash<int, QHash<QString, int>> filledFields;
        for (int frame : m_project.annotatedFrameIndices()) {
            const FrameAnnotations &stored = m_project.annotationsAt(frame);
            if (stored.isLeftOut())
                continue;
            const QSize size = m_project.frameSize(frame);
            const QRectF image(QPointF(0, 0), QSizeF(size));
            QVector<AnnoShape> shapes;
            for (const AnnoShape &shape : m_project.resolvedShapes(frame)) {
                const AnnoTrack *track = shape.trackId() >= 0 ? m_project.tracks().track(shape.trackId()) : nullptr;
                // Between its keyframes a track repeats what is wrong on them.
                if (!track || track->hasKeyframeAt(frame))
                    shapes.append(shape);
            }
            m_result.labels += int(shapes.size());
            for (int i = 0; i < shapes.size(); ++i) {
                const AnnoShape &shape = shapes.at(i);
                const QRectF box = shape.boundingRect();
                const LabelClass *label = m_project.labelSchema().findClass(shape.labelId());
                if (label) {
                    for (const ClassField &field : label->fields) {
                        if (field.accepted(shape.attributes().value(field.name)).isValid())
                            ++filledFields[label->id][field.name];
                        else if (field.applies(shape.attributes()))
                            emptyFields[label->id][field.name].append({frame, shape.ref(), -1, {}, tr("%1 without %2").arg(label->name, field.name)});
                    }
                }
                if (shape.type() == ShapeType::Keypoint || shape.type() == ShapeType::Skeleton) {
                    if (!size.isEmpty() && !image.adjusted(-1, -1, 1, 1).contains(box.center()))
                        outside.append({frame, shape.ref(), -1, {}, tr("beside the image")});
                    continue;
                }
                const bool line = shape.type() == ShapeType::Polyline;
                if (line ? box.width() < 1.0 && box.height() < 1.0 : box.width() < 1.0 || box.height() < 1.0) {
                    sizeless.append({frame, shape.ref(), -1, {}, tr("%1 x %2 pixels").arg(box.width(), 0, 'f', 1).arg(box.height(), 0, 'f', 1)});
                    continue;
                }
                if (!size.isEmpty()) {
                    const QRectF inside = box.intersected(image);
                    const double out = 1.0 - inside.width() * inside.height() / std::max(1e-9, box.width() * box.height());
                    if (!line && !image.adjusted(-1.5, -1.5, 1.5, 1.5).contains(box))
                        outside.append({frame, shape.ref(), -1, {}, tr("%1 of it beside the image").arg(percent(out))});
                }
                if (line)
                    continue;
                if (std::min(box.width(), box.height()) < m_options.leastSide)
                    tiny.append({frame, shape.ref(), -1, {}, tr("%1 x %2 pixels").arg(std::lround(box.width())).arg(std::lround(box.height()))});
                if (shape.type() == ShapeType::Polygon) {
                    if (shape.points().size() < 3)
                        unfinished.append({frame, shape.ref(), -1, {}, tr("%1 points").arg(shape.points().size())});
                    else if (crossesItself(shape.points()))
                        crossed.append({frame, shape.ref(), -1, {}, {}});
                }
                const bool atEdge = !size.isEmpty() && !image.adjusted(2, 2, -2, -2).contains(box);
                byClass[shape.labelId()].append({frame, shape.ref(), std::log2(box.width() * box.height()), std::log2(box.width() / box.height()), atEdge});
                for (int k = 0; k < i; ++k) {
                    const AnnoShape &other = shapes.at(k);
                    if (other.type() != shape.type() || overlap(box, other.boundingRect()) < 0.92)
                        continue;
                    // Parts of one object lie apart; a ring in a ring does not.
                    const QVariant group = shape.attributes().value(QLatin1String(ShapeAttribute::kObjectGroup));
                    if (group.isValid() && group == other.attributes().value(QLatin1String(ShapeAttribute::kObjectGroup)))
                        continue;
                    if (other.labelId() == shape.labelId()) {
                        twice.append({frame, shape.ref(), -1, other.ref(), {}});
                    } else {
                        const LabelClass *second = m_project.labelSchema().findClass(other.labelId());
                        twoClasses.append({frame, shape.ref(), -1, other.ref(),
                                           tr("%1 and %2").arg(label ? label->name : tr("no class"), second ? second->name : tr("no class"))});
                    }
                    break;
                }
            }
        }
        add("doubled_labels", Level::Problem, counted(twice.size(), "1 object is labelled twice", "%1 objects are labelled twice"),
            tr("Two labels of the same class lie on each other. The model would learn to find everything twice."), twice);
        add("outside_image", Level::Problem, counted(outside.size(), "1 label reaches beyond its image", "%1 labels reach beyond their image"),
            tr("Many training programs refuse such boxes or cut them. Here they can be cut at the edge."), outside);
        add("no_size", Level::Problem, counted(sizeless.size(), "1 label has no size", "%1 labels have no size"),
            tr("Often a slip of the mouse. Training programs stop at them, or skip them without a word."), sizeless);
        add("unfinished_outlines", Level::Problem, counted(unfinished.size(), "1 outline has less than three points", "%1 outlines have less than three points"),
            tr("It encloses nothing."), unfinished);
        add("two_classes", Level::Advice, counted(twoClasses.size(), "1 object has two classes", "%1 objects have two classes"),
            tr("Two labels of different classes lie on each other. Mostly one of them is meant."), twoClasses);
        add("crossed_outlines", Level::Advice, counted(crossed.size(), "1 outline crosses itself", "%1 outlines cross themselves"),
            tr("What is inside of it is then not clear, and programs fill it differently."), crossed);
        add("tiny_labels", Level::Advice, counted(tiny.size(), "1 label is tiny", "%1 labels are tiny"),
            tr("Less than %1 pixels wide or high. A model hardly sees them; often they are what an object cut by the edge of the image "
               "left, or a slip of the mouse.").arg(m_options.leastSide), tiny);

        QVector<Item> oddSize, oddShape;
        for (auto it = byClass.constBegin(); it != byClass.constEnd(); ++it) {
            if (it->size() < 30)
                continue;
            QVector<double> areas, shapes;
            for (const Seen &one : *it) {
                areas.append(one.area);
                if (!one.atEdge)
                    shapes.append(one.shape);
            }
            const Usual area = Usual::of(areas);
            const Usual shape = Usual::of(shapes);
            for (const Seen &one : *it) {
                const double off = one.area - area.middle;
                if (std::abs(off) > std::max(4.5 * area.spread, 4.0) / m_strict) {
                    oddSize.append({one.frame, one.ref, -1, {}, tr("%1 times the usual area").arg(std::exp2(off), 0, off < 0 ? 'g' : 'f', off < 0 ? 2 : 0)});
                } else if (!one.atEdge && std::abs(one.shape - shape.middle) > std::max(5.0 * shape.spread, 2.0) / m_strict) {
                    oddShape.append({one.frame, one.ref, -1, {}, one.shape > shape.middle ? tr("much wider than usual") : tr("much taller than usual")});
                }
            }
        }
        byFrame(&oddSize);
        byFrame(&oddShape);
        add("odd_label_size", Level::Advice, counted(oddSize.size(), "1 label is far larger or smaller than others of its class",
                                                     "%1 labels are far larger or smaller than others of their class"),
            tr("Perhaps right, for an object that is very near or far. Perhaps the class is wrong, or the box holds a whole group."), oddSize);
        add("odd_label_shape", Level::Advice, counted(oddShape.size(), "1 label has another shape than others of its class",
                                                      "%1 labels have another shape than others of their class"),
            tr("Much wider or taller, though it is not cut by the edge of the image. Perhaps the class is wrong, or a part is missing."), oddShape);

        // A field that nobody fills in is not in use; one with gaps was forgotten here and there.
        QVector<Item> gaps;
        for (auto label = emptyFields.constBegin(); label != emptyFields.constEnd(); ++label) {
            for (auto field = label->constBegin(); field != label->constEnd(); ++field) {
                if (filledFields.value(label.key()).value(field.key()) > field->size())
                    gaps += *field;
            }
        }
        byFrame(&gaps);
        add("empty_fields", Level::Advice, counted(gaps.size(), "1 field was left empty", "%1 fields were left empty"),
            tr("Most other objects of the class have a value there."), gaps);
    }

    void classes()
    {
        QHash<int, int> objects;
        QHash<int, QHash<int, int>> inPart;
        QVector<Item> unlabelled;
        const DatasetSplit &split = m_project.datasetSplit();
        int labelled = 0;
        const QList<int> annotated = m_project.annotatedFrameIndices();
        const QSet<int> hasSomething(annotated.begin(), annotated.end());
        for (int frame : annotated) {
            if (m_project.annotationsAt(frame).isLeftOut())
                continue;
            ++labelled;
            for (const AnnoShape &shape : m_project.resolvedShapes(frame)) {
                ++objects[shape.labelId()];
                if (!split.isEmpty())
                    ++inPart[shape.labelId()][int(split.frames.value(frame, DatasetPart::Train))];
            }
        }
        if (labelled == 0)
            return;
        if (!m_project.isVideoSource()) {
            for (int frame = 0; frame < m_project.frameCount(); ++frame) {
                const FrameAnnotations &stored = m_project.annotationsAt(frame);
                if (!hasSomething.contains(frame) && !stored.boxesComplete() && !stored.isDone() && !stored.isLeftOut())
                    unlabelled.append({frame, {}, -1, {}, {}});
            }
        }
        add("unlabelled", Level::Advice, counted(unlabelled.size(), "1 image has no labels", "%1 images have no labels"),
            tr("Nobody has said whether there is nothing on them or whether they are still to be labelled. Mark empty ones as done: they "
               "teach a model what is nothing."), unlabelled);

        QStringList few, absent;
        int most = 0;
        int least = INT_MAX;
        QString mostName, leastName;
        for (const LabelClass &label : m_project.labelSchema().classes()) {
            const int count = objects.value(label.id);
            if (count == 0)
                continue;
            if (count < m_options.leastExamples)
                few.append(QStringLiteral("%1 (%2)").arg(label.name).arg(count));
            if (count > most) {
                most = count;
                mostName = label.name;
            }
            if (count < least) {
                least = count;
                leastName = label.name;
            }
            if (!split.isEmpty() && split.count(DatasetPart::Val) > 0 && inPart.value(label.id).value(int(DatasetPart::Val)) == 0)
                absent.append(label.name);
        }
        if (!few.isEmpty()) {
            add("few_examples", Level::Note, counted(few.size(), "1 class has few examples", "%1 classes have few examples"),
                tr("Less than %1 objects: %2. A model learns little from so few; find more, or join similar classes.")
                    .arg(m_options.leastExamples).arg(few.join(QStringLiteral(", "))), {});
        }
        if (!absent.isEmpty()) {
            add("not_in_validation", Level::Note, counted(absent.size(), "1 class is missing in validation", "%1 classes are missing in validation"),
                tr("%1. Nobody would notice that the model does not find them.").arg(absent.join(QStringLiteral(", "))), {});
        }
        if (most > 50 * std::max(1, least) && mostName != leastName) {
            add("imbalance", Level::Note, tr("%1 is %2 times as common as %3").arg(mostName).arg(most / std::max(1, least)).arg(leastName),
                tr("The model will care little about the rare class. More images with it help most."), {});
        }
    }

    void tracks()
    {
        QVector<Item> jumps, blinks;
        QVector<int> lengths;
        for (const AnnoTrack &track : m_project.tracks().tracks())
            lengths.append(track.liveFrameCount());
        QVector<double> asDouble(lengths.begin(), lengths.end());
        const double usualLength = medianOf(asDouble);
        for (const AnnoTrack &track : m_project.tracks().tracks()) {
            const QString ref = QStringLiteral("track:%1").arg(track.id());
            if (usualLength >= 20 && track.liveFrameCount() <= 2 && track.liveFrameCount() > 0)
                blinks.append({track.firstFrame(), ref, -1, {}, counted(track.liveFrameCount(), "1 frame", "%1 frames")});
            struct Step
            {
                int frame;
                double speed;    // widths of the object, per frame
                double growth;   // how many times its area, up or down
                double shared;
                int gap;
            };
            QVector<Step> steps;
            std::optional<AnnoShape> before;
            int beforeFrame = -1;
            for (int frame : track.keyframeFrames()) {
                const std::optional<AnnoShape> shape = track.shapeAt(frame);
                if (shape && before) {
                    const QRectF a = before->boundingRect();
                    const QRectF b = shape->boundingRect();
                    const double size = std::max({1.0, (a.width() + b.width()) / 2, (a.height() + b.height()) / 2});
                    const QPointF moved = b.center() - a.center();
                    const int gap = frame - beforeFrame;
                    const double areaA = std::max(1.0, a.width() * a.height());
                    const double areaB = std::max(1.0, b.width() * b.height());
                    steps.append({frame, std::hypot(moved.x(), moved.y()) / size / gap, std::max(areaA, areaB) / std::min(areaA, areaB), overlap(a, b), gap});
                }
                before = shape;
                beforeFrame = frame;
            }
            if (steps.size() < 3)
                continue;
            QVector<double> speeds;
            for (const Step &step : steps)
                speeds.append(step.speed);
            const double usual = medianOf(speeds);
            for (const Step &step : steps) {
                // Small fast objects move their own size in every frame; then that is usual.
                if (step.shared < 0.01 && step.speed > std::max(1.0, 6.0 * usual) / m_strict)
                    jumps.append({step.frame, ref, -1, {}, tr("jumps %1 times its size").arg(step.speed * step.gap, 0, 'f', 1)});
                else if (step.gap <= 3 && step.growth > 4.0 / m_strict)
                    jumps.append({step.frame, ref, -1, {}, tr("%1 times as large or small at once").arg(step.growth, 0, 'f', 1)});
            }
        }
        add("track_jumps", Level::Advice, counted(jumps.size(), "1 track jumps", "%1 tracks jump at once"),
            tr("From one frame to the next the object is somewhere else, or of another size. Perhaps the track went over to another object."), jumps);
        add("short_tracks", Level::Advice, counted(blinks.size(), "1 track is there for a moment only", "%1 tracks are there for a moment only"),
            tr("One or two frames, where others last for many. Often something that was found by mistake."), blinks);
    }

    const Project &m_project;
    const Options m_options;
    const double m_strict;
    QList<int> m_frames;
    Result m_result;
};

} // namespace

Result run(const Project &project, const Options &options, QHash<int, Measures> known)
{
    return Checker(project, options, std::move(known)).run();
}

// ---- the cache --------------------------------------------------------------------------

QString Cache::stampOf(const Project &project, int frame)
{
    if (project.isVideoSource())
        return QStringLiteral("frame");
    const QFileInfo file(project.framePath(frame));
    return QStringLiteral("%1 %2").arg(file.size()).arg(file.lastModified().toMSecsSinceEpoch());
}

QString Cache::path(const Project &project)
{
    QString key = QFileInfo(project.sourcePath()).absoluteFilePath();
    if (project.isVideoSource()) {
        const QFileInfo file(key);
        key += QStringLiteral(" %1 %2").arg(file.size()).arg(file.lastModified().toMSecsSinceEpoch());
    }
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/quality/")
           + QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex()) + QStringLiteral(".measures");
}

bool Cache::save(const Project &project, const QHash<int, Measures> &measures)
{
    const QString file = path(project);
    QDir().mkpath(QFileInfo(file).absolutePath());
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    QDataStream stream(&out);
    stream.setVersion(QDataStream::Qt_6_0);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
    stream << kMagic << kVersion << qint32(measures.size());
    for (auto it = measures.constBegin(); it != measures.constEnd(); ++it) {
        const Measures &m = it.value();
        stream << (project.isVideoSource() ? QString::number(it.key()) : project.frameLabel(it.key())) << stampOf(project, it.key())
               << m;
    }
    return stream.status() == QDataStream::Ok && out.commit();
}

QHash<int, Measures> Cache::load(const Project &project)
{
    QFile file(path(project));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QDataStream stream(&file);
    stream.setVersion(QDataStream::Qt_6_0);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
    quint32 magic = 0, version = 0;
    qint32 count = 0;
    stream >> magic >> version >> count;
    if (magic != kMagic || version != kVersion || count < 0)
        return {};
    QHash<QString, int> frameOf;
    if (!project.isVideoSource()) {
        for (int frame = 0; frame < project.frameCount(); ++frame)
            frameOf.insert(project.frameLabel(frame), frame);
    }
    QHash<int, Measures> measures;
    for (int i = 0; i < count && stream.status() == QDataStream::Ok; ++i) {
        QString name, stamp;
        Measures m;
        stream >> name >> stamp >> m;
        if (stream.status() != QDataStream::Ok)
            break;
        const int frame = project.isVideoSource() ? name.toInt() : frameOf.value(name, -1);
        if (frame >= 0 && frame < project.frameCount() && stampOf(project, frame) == stamp)
            measures.insert(frame, m);
    }
    return measures;
}

} // namespace QualityCheck
