#include "vlmtalks.h"

#include "steadychance.h"

#include "../core/project.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <random>

namespace {

using Vlm::Talk;
using Vlm::TalkOptions;
using Vlm::TalkReport;

QString seconds(double value)
{
    return QString::number(value, 'f', 1);
}

// "00:03.20", as Qwen writes moments.
QString clock(double value)
{
    const int hundredths = int(std::lround(value * 100.0));
    return QStringLiteral("%1:%2.%3").arg(hundredths / 6000, 2, 10, QLatin1Char('0'))
        .arg(hundredths / 100 % 60, 2, 10, QLatin1Char('0')).arg(hundredths % 100, 2, 10, QLatin1Char('0'));
}

// As a JSON string.
QString quoted(const QString &text)
{
    const QString list = QString::fromUtf8(QJsonDocument(QJsonArray{text}).toJson(QJsonDocument::Compact));
    return list.mid(1, list.size() - 2);
}

QString plain(const QString &text)
{
    return text.simplified().toCaseFolded();
}

// The words of the questions. Qwen's are those of its own guide.
struct Wording
{
    VlmModel model;
    bool hindi;

    QString when(const QString &event) const
    {
        if (hindi)
            return QStringLiteral("वीडियो में यह कब होता है: \"%1\"? समय सेकंड में बताइए।").arg(event);
        return QStringLiteral("Given the query '%1', when does the described content occur in the video? Use 'seconds' for "
                              "time format.").arg(event);
    }
    QString during(const QVector<QPair<double, double>> &spans) const
    {
        QStringList parts;
        for (const auto &[from, to] : spans)
            parts << (hindi ? QStringLiteral("%1 से %2 सेकंड तक") : QStringLiteral("from %1 - %2 seconds")).arg(seconds(from), seconds(to));
        return hindi ? QStringLiteral("यह %1 होता है।").arg(parts.join(QStringLiteral(" और ")))
                     : QStringLiteral("The event happens %1.").arg(parts.join(QStringLiteral(" and ")));
    }
    QString never() const
    {
        return hindi ? QStringLiteral("यह इस वीडियो में नहीं होता।") : QStringLiteral("It does not happen in this video.");
    }
    QString what(double from, double to) const
    {
        return (hindi ? QStringLiteral("वीडियो में %1 से %2 सेकंड के बीच क्या होता है?")
                      : QStringLiteral("What happens in the video from %1 to %2 seconds?")).arg(seconds(from), seconds(to));
    }
    QString list() const
    {
        if (hindi)
            return QStringLiteral("वीडियो में क्या-क्या होता है? हर घटना के शुरू और अंत का समय 'mm:ss.ff' में, JSON में दीजिए।");
        return QStringLiteral("Localize a series of activity events in the video, output the start and end timestamp for each "
                              "event, and describe each event with sentences. Provide the result in json format with "
                              "'mm:ss.ff' format for time depiction.");
    }
};

class Maker
{
public:
    Maker(const Project &project, const TalkOptions &options, VlmModel model, const QMap<int, DatasetPart> &parts,
          double val, double test, quint32 seed, TalkReport *report)
        : m_project(project), m_options(options), m_model(model), m_parts(parts), m_val(val), m_test(test), m_seed(seed),
          m_report(report), m_media(project.mediaTexts()), m_rate(project.clipRate())
    {
    }

    QVector<Talk> make()
    {
        if (m_options.chats)
            chats();
        if (m_options.events)
            events();
        keepTogether();
        return m_talks;
    }

private:
    // A stretch of the video and the talks about it.
    struct Clip
    {
        int from = 0;
        int to = 0;
        QString id;
        QList<int> frames;         // whose part of the dataset decides
        int first = 0;             // of m_talks
        int count = 0;
    };

    bool isKnown(const QList<int> &frames) const
    {
        return std::any_of(frames.cbegin(), frames.cend(), [this](int frame) { return m_parts.contains(frame); });
    }

    void give(const Clip &clip, DatasetPart part)
    {
        for (int i = clip.first; i < clip.first + clip.count; ++i)
            m_talks[i].part = part;
    }

    // Two events a few seconds apart show the same frames in their clips. Held out is only what
    // no clip in training shows, so clips that overlap go to one part. Where that would be most
    // of them, one stretch of the video is held out instead.
    void keepTogether()
    {
        m_clips.removeIf([](const Clip &clip) { return clip.count == 0; });
        if (m_val + m_test <= 0.0 || m_clips.size() < 2)
            return;
        std::stable_sort(m_clips.begin(), m_clips.end(), [](const Clip &a, const Clip &b) { return a.from != b.from ? a.from < b.from : a.to < b.to; });
        for (qsizetype begin = 0; begin < m_clips.size();) {
            qsizetype end = begin + 1;
            QList<int> frames = m_clips.at(begin).frames;
            for (int last = m_clips.at(begin).to; end < m_clips.size() && m_clips.at(end).from <= last; ++end) {
                last = std::max(last, m_clips.at(end).to);
                frames += m_clips.at(end).frames;
            }
            const bool most = (end - begin) * 2 > m_clips.size();
            if (end - begin >= 4 && most) {
                divide(begin, end, isKnown(frames));
            } else if (end - begin > 1) {
                const DatasetPart part = most && !isKnown(frames) ? DatasetPart::Train : partOf(m_clips.at(begin).id, frames);
                for (qsizetype i = begin; i < end; ++i)
                    give(m_clips.at(i), part);
            }
            begin = end;
        }

        QSet<qsizetype> shared;
        for (qsizetype i = 0; i < m_clips.size(); ++i) {
            for (qsizetype k = i + 1; k < m_clips.size() && m_clips.at(k).from <= m_clips.at(i).to; ++k) {
                if (m_talks.at(m_clips.at(i).first).part != m_talks.at(m_clips.at(k).first).part)
                    shared << i << k;
            }
        }
        m_report->sharedClips = int(shared.size());
    }

    void divide(qsizetype begin, qsizetype end, bool known)
    {
        if (known) {
            // The images are divided already, in long runs: each clip as its own, and one whose
            // images say nothing as the clip beside it.
            qsizetype at = begin;
            while (!isKnown(m_clips.at(at).frames))
                ++at;
            DatasetPart part = m_talks.at(m_clips.at(at).first).part;
            for (qsizetype i = begin; i < end; ++i) {
                if (isKnown(m_clips.at(i).frames))
                    part = m_talks.at(m_clips.at(i).first).part;
                give(m_clips.at(i), part);
            }
            return;
        }
        const int all = int(end - begin);
        const auto share = [all](double of, int most) { return of > 0.0 ? std::clamp(int(std::lround(all * of)), std::min(1, most), most) : 0; };
        const int test = share(m_test, all - 1), val = share(m_val, all - 1 - test);
        std::mt19937 rng(m_seed ^ 0x5b1eu);
        const int from = int(SteadyChance::below(rng, quint32(all - val - test + 1)));
        for (int i = 0; i < all; ++i)
            give(m_clips.at(begin + i), i < from || i >= from + val + test ? DatasetPart::Train : i < from + val ? DatasetPart::Val : DatasetPart::Test);
    }

    // A chat stays in one part in every export. Where the boxes of its images are
    // held out, so is it; else it goes by its name.
    DatasetPart partOf(const QString &id, const QList<int> &frames) const
    {
        QMap<DatasetPart, int> known;
        for (int frame : frames) {
            if (m_parts.contains(frame))
                ++known[m_parts.value(frame)];
        }
        if (!known.isEmpty()) {
            auto most = known.constBegin();
            for (auto it = known.constBegin(); it != known.constEnd(); ++it) {
                if (it.value() > most.value())
                    most = it;
            }
            return most.key();
        }
        const QByteArray hash = QCryptographicHash::hash(id.toUtf8() + QByteArray::number(m_seed), QCryptographicHash::Md5);
        const double at = (quint8(hash.at(0)) * 256 + quint8(hash.at(1))) / 65536.0;
        return at < m_val ? DatasetPart::Val : at < m_val + m_test ? DatasetPart::Test : DatasetPart::Train;
    }

    bool reviewed(const TextOrigin &origin)
    {
        if (!origin.isDraft() || m_options.unreviewed)
            return true;
        ++m_report->unreviewed;
        return false;
    }

    // InternVL is told nothing about time, so the question says it.
    QString withTimes(const QString &question, const Talk &talk) const
    {
        if (m_model != VlmModel::InternVl)
            return question;
        return QStringLiteral("The video is %1 seconds long. A frame was taken every %2 seconds. ")
                   .arg(seconds(talk.seconds(int(talk.frames.size()) - 1)), QString::number(1.0 / talk.rate, 'g', 3)) + question;
    }

    void chats()
    {
        for (const Conversation &c : m_media.conversations) {
            if (c.isEmpty() || !reviewed(c.origin))
                continue;
            Talk talk;
            talk.language = c.language;
            talk.clip = c.kind == Conversation::Kind::Clip;
            if (talk.clip) {
                if (m_rate <= 0.0) {
                    ++m_report->noRate;
                    continue;
                }
                talk.frames = Vlm::framesOfClip(c.from, c.to, m_rate, m_options, &talk.rate);
                talk.task = QStringLiteral("clip");
            } else {
                talk.frames = c.frames;
                talk.task = c.frames.size() > 1 ? QStringLiteral("images") : QStringLiteral("chat");
            }
            if (talk.frames.isEmpty())
                continue;
            for (const Conversation::Turn &turn : c.turns) {
                // Later questions may lean on one that is unfinished.
                if (turn.isEmpty())
                    break;
                talk.turns.append({turn.question.trimmed(), turn.answer.trimmed()});
            }
            if (talk.turns.isEmpty())
                continue;
            talk.part = partOf(c.id, talk.frames);
            if (talk.clip)
                m_clips.append({c.from, c.to, c.id, talk.frames, int(m_talks.size()), 1});
            m_talks.append(talk);
        }
    }

    void events()
    {
        QMap<QString, QVector<TimedEvent>> byLanguage;
        QVector<TimedEvent> all;
        for (const TimedEvent &event : m_media.events) {
            if (event.isEmpty())
                continue;
            all.append(event);   // a draft happens too, although it is not trained on
            if (reviewed(event.origin))
                byLanguage[event.language].append(event);
        }
        if (byLanguage.isEmpty())
            return;
        if (m_rate <= 0.0) {
            for (const QVector<TimedEvent> &here : std::as_const(byLanguage))
                m_report->noRate += int(here.size());
            return;
        }
        m_report->listsLeftOut = !m_media.eventsComplete;
        for (auto it = byLanguage.begin(); it != byLanguage.end(); ++it) {
            std::sort(it->begin(), it->end(), [](const TimedEvent &a, const TimedEvent &b) {
                return a.from != b.from ? a.from < b.from : a.to < b.to;
            });
            eventsIn(*it, it.key(), all);
        }
    }

    // The same event, described in another language.
    static bool isTranslation(const TimedEvent &a, const TimedEvent &b)
    {
        const int slack = std::max(2, (a.to - a.from) / 5);
        return a.language != b.language && std::abs(a.from - b.from) <= slack && std::abs(a.to - b.to) <= slack;
    }

    // `events` are those in `language` that may be trained on, `all` every one there is.
    void eventsIn(const QVector<TimedEvent> &events, const QString &language, const QVector<TimedEvent> &all)
    {
        const auto isTold = [&events](const TimedEvent &other) {
            return std::any_of(events.begin(), events.end(), [&other](const TimedEvent &event) {
                return event.id == other.id || isTranslation(event, other);
            });
        };
        const Wording words{m_model, language == QLatin1String("hi")};
        const int longest = int(m_options.longestSeconds * m_rate);
        std::mt19937 rng(m_seed ^ 0x71aeu);
        QSet<QString> listed;
        int asked = 0;
        for (const TimedEvent &event : events) {
            const int length = event.to - event.from;
            if (length > longest * 0.8) {
                ++m_report->tooLong;
                continue;
            }
            // Something before and after, never the same amount, so that the middle is
            // not always the answer. The same choice in every export.
            std::seed_seq own{m_seed, quint32(event.from), quint32(event.to)};
            rng.seed(own);
            const int room = std::min(longest - length, std::max(int(4 * m_rate), 3 * length));
            const int before = int(SteadyChance::below(rng, quint32(room) + 1));
            const int from = std::max(0, event.from - before);
            const int to = std::min(m_project.frameCount() - 1, event.to + room - before);

            Talk talk;
            talk.clip = true;
            talk.language = language;
            talk.frames = Vlm::framesOfClip(from, to, m_rate, m_options, &talk.rate);
            talk.part = partOf(event.id, {(event.from + event.to) / 2});
            m_clips.append({from, to, event.id, {(event.from + event.to) / 2}, int(m_talks.size()), 0});
            const auto add = [this](const Talk &one) {
                m_talks.append(one);
                ++m_clips.last().count;
            };
            const double end = talk.seconds(int(talk.frames.size()) - 1);
            const auto at = [&](int frame) { return std::clamp((frame - from) / m_rate, 0.0, std::max(end, (to - from) / m_rate)); };

            QVector<TimedEvent> inside;
            QSet<QString> present, cut;
            for (const TimedEvent &other : events) {
                if (other.to < from || other.from > to)
                    continue;
                present.insert(plain(other.text));
                if (other.from >= from && other.to <= to)
                    inside.append(other);
                else
                    cut.insert(plain(other.text));
            }

            // ---- when does it happen? Not asked where the edge cuts another of the same.
            if (!cut.contains(plain(event.text))) {
                QVector<QPair<double, double>> spans;
                for (const TimedEvent &other : std::as_const(inside)) {
                    if (plain(other.text) == plain(event.text))
                        spans.append({at(other.from), at(other.to)});
                }
                Talk when = talk;
                when.task = QStringLiteral("event_when");
                when.turns = {{withTimes(words.when(event.text.trimmed()), talk), words.during(spans)}};
                add(when);
            }
            // ---- what happens then? Only where it is one thing.
            const bool alone = std::none_of(all.begin(), all.end(), [&event](const TimedEvent &other) {
                return other.id != event.id && other.from <= event.to && other.to >= event.from && !isTranslation(event, other);
            });
            if (alone) {
                Talk what = talk;
                what.task = QStringLiteral("event_what");
                what.turns = {{withTimes(words.what(at(event.from), at(event.to)), talk), event.text.trimmed()}};
                add(what);
            }
            // Something that is only told in another language would be missing in a list.
            const bool allTold = std::all_of(all.begin(), all.end(), [&](const TimedEvent &other) {
                return other.to < from || other.from > to || isTold(other);
            });
            if (!m_media.eventsComplete || !allTold)
                continue;

            // ---- everything that happens, and what does not: only when all is marked
            QStringList ids;
            QStringList rows;
            for (const TimedEvent &other : std::as_const(inside)) {
                ids << other.id;
                rows << QStringLiteral("\t{\"start\": \"%1\", \"end\": \"%2\", \"description\": %3}")
                           .arg(clock(at(other.from)), clock(at(other.to)), quoted(other.text.trimmed()));
            }
            if (cut.isEmpty() && !listed.contains(ids.join(QLatin1Char(' ')))) {
                listed.insert(ids.join(QLatin1Char(' ')));
                Talk list = talk;
                list.task = QStringLiteral("event_list");
                list.turns = {{withTimes(words.list(), talk),
                               rows.isEmpty() ? QStringLiteral("```json\n[]\n```")
                                              : QStringLiteral("```json\n[\n%1\n]\n```").arg(rows.join(QStringLiteral(",\n")))}};
                add(list);
            }
            if (++asked % 3 == 0) {
                QStringList absent;
                for (const TimedEvent &other : events) {
                    if (!present.contains(plain(other.text)) && !absent.contains(other.text.trimmed()))
                        absent << other.text.trimmed();
                }
                if (!absent.isEmpty()) {
                    Talk none = talk;
                    none.task = QStringLiteral("event_when");
                    none.turns = {{withTimes(words.when(absent.at(int(rng() % quint32(absent.size())))), talk), words.never()}};
                    add(none);
                }
            }
        }
    }

    const Project &m_project;
    const TalkOptions &m_options;
    VlmModel m_model;
    const QMap<int, DatasetPart> &m_parts;
    double m_val;
    double m_test;
    quint32 m_seed;
    TalkReport *m_report;
    const MediaTexts &m_media;
    double m_rate;
    QVector<Talk> m_talks;
    QVector<Clip> m_clips;
};

} // namespace

QList<int> Vlm::framesOfClip(int from, int to, double videoRate, const TalkOptions &options, double *rate)
{
    const int most = std::max(2, options.mostFrames);
    int step = std::max(1, int(std::lround(videoRate / std::max(0.01, options.perSecond))));
    if ((to - from) / step + 1 > most)
        step = int(std::ceil(double(to - from) / (most - 1)));
    QList<int> frames;
    for (int frame = from; frame <= to; frame += step)
        frames.append(frame);
    if (rate)
        *rate = videoRate / step;
    return frames;
}

QVector<Vlm::Talk> Vlm::talksOf(const Project &project, const TalkOptions &options, VlmModel model,
                                const QMap<int, DatasetPart> &parts, double valSplit, double testSplit, quint32 seed,
                                TalkReport *report)
{
    TalkReport ignored;
    TalkReport &out = report ? *report : ignored;
    if (project.mediaTexts().conversations.isEmpty() && project.mediaTexts().events.isEmpty())
        return {};
    if (!VlmModels::isChat(model)) {
        const MediaTexts &media = project.mediaTexts();
        for (const Conversation &c : media.conversations)
            out.otherModel += options.chats && !c.isEmpty() ? 1 : 0;
        for (const TimedEvent &event : media.events)
            out.otherModel += options.events && !event.isEmpty() ? 1 : 0;
        return {};
    }
    return Maker(project, options, model, parts, valSplit, testSplit, seed, &out).make();
}
