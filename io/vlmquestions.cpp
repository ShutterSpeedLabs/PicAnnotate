#include "vlmquestions.h"

#include "../core/labelschema.h"

#include <QHash>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace Vlm {

namespace {

constexpr int kMostCounted = 15;     // beyond that people do not count either
constexpr double kSmallest = 0.015;  // of the image; a model sees nothing of what is smaller
constexpr double kGap = 0.02;        // of the image's width, between two objects' boxes

// What the questions need to know about one frame.
struct Seen
{
    int frame = -1;
    int budget = 0;                          // questions it may still get
    QMap<QString, QVector<Object>> objects;  // by the class's name, those with a box
    QSet<QString> unsure;                    // partly a crowd, a point or a speck: not countable
};

// Two classes with one name in training are one here too.
struct Class
{
    QString name;
    const LabelClass *label = nullptr;
};

class Maker
{
public:
    Maker(const QMap<int, Frame> &content, const QList<int> &frames, const LabelSchema &schema,
          const DatasetClasses &classes, const Options::FromBoxes &options, const QuestionWordings &wordings,
          quint32 seed, BoxQuestionReport *report)
        : m_options(options), m_wordings(wordings), m_rng(seed), m_report(report)
    {
        QSet<QString> known;
        for (const LabelClass &label : schema.classes()) {
            const QString name = label.trainingName();
            if (classes.boxed.contains(name) && !known.contains(name)) {
                known.insert(name);
                m_classes.append({name, &label});
            }
        }
        for (int frame : frames) {
            const Frame &here = *content.constFind(frame);
            if (!here.boxesComplete || here.imageSize.isEmpty())
                continue;
            Seen seen;
            seen.frame = frame;
            seen.budget = options.perImage;
            for (const Item &item : itemsOf(here, schema)) {
                const Box &box = item.object.box;
                if (item.crowd || !item.object.hasBox
                    || std::max(box.xmax - box.xmin, box.ymax - box.ymin) < kSmallest)
                    seen.unsure.insert(item.object.label);
                else
                    seen.objects[item.object.label].append(item.object);
            }
            m_seen.append(seen);
        }
    }

    QMap<int, QVector<Record>> make()
    {
        if (m_seen.isEmpty() || m_classes.isEmpty())
            return {};
        // The kinds that need partners among other images choose first.
        if (m_options.present)
            presence();
        if (m_options.count)
            counting();
        if (m_options.side)
            sides();
        if (m_options.place)
            places();
        if (m_options.list)
            listing();
        if (m_options.refer)
            phrases();
        return m_records;
    }

private:
    // ---- chance that is the same on every compiler ------------------------------
    int below(int n) { return n > 1 ? int(m_rng() % quint32(n)) : 0; }
    template<typename T>
    void shuffle(QVector<T> *list)
    {
        for (int i = int(list->size()) - 1; i > 0; --i)
            std::swap((*list)[i], (*list)[below(i + 1)]);
    }

    static int countOf(const Seen &seen, const QString &name) { return int(seen.objects.value(name).size()); }

    // ---- wording ------------------------------------------------------------------

    // One of the languages every one of these classes has a name in; "" for none.
    QString languageFor(const QVector<const LabelClass *> &labels)
    {
        QStringList able;
        for (const QString &language : m_options.languages) {
            bool all = true;
            for (const LabelClass *label : labels) {
                if (label->trainingName(language).isEmpty()) {
                    all = false;
                    if (m_report && !m_report->unnamed.value(language).contains(label->trainingName()))
                        m_report->unnamed[language].append(label->trainingName());
                }
            }
            if (all)
                able.append(language);
        }
        return able.isEmpty() ? QString() : able.at(below(int(able.size())));
    }

    // The class's name, or now and then another word for it.
    QString nameOf(const LabelClass *label, const QString &language)
    {
        if (language != QLatin1String("en"))
            return label->trainingName(language);
        const int pick = below(int(label->words.synonyms.size()) + 2);
        return pick < 2 ? label->trainingName() : label->words.synonyms.at(pick - 2);
    }

    QString worded(BoxQuestion question, const QString &language)
    {
        const QStringList ways = m_wordings.of(question, language);
        return ways.at(below(int(ways.size())));
    }

    QString about(BoxQuestion question, const QString &language, const LabelClass *label)
    {
        QString text = worded(question, language);
        const bool plural = text.contains(QLatin1String("{classes}"));
        const QString name = plural && language == QLatin1String("en") ? label->trainingName()
                                                                      : nameOf(label, language);
        text.replace(QLatin1String("{classes}"), label->trainingPlural(language));
        text.replace(QLatin1String("{class}"), name);
        text.replace(QLatin1String("{a}"), language == QLatin1String("en") ? label->withArticle(name) : name);
        return text;
    }

    static QString yesNo(bool yes, const QString &language)
    {
        if (language == QLatin1String("hi"))
            return yes ? QStringLiteral("हाँ") : QStringLiteral("नहीं");
        return yes ? QStringLiteral("yes") : QStringLiteral("no");
    }

    static QString sideWord(bool left, const QString &language)
    {
        if (language == QLatin1String("hi"))
            return left ? QStringLiteral("बाईं") : QStringLiteral("दाईं");
        return left ? QStringLiteral("left") : QStringLiteral("right");
    }

    void ask(Seen *seen, BoxQuestion about, const QString &language, const QString &question, const QString &answer)
    {
        Record record;
        record.task = Task::Question;
        record.language = language;
        record.question = question;
        record.text = answer;
        record.madeAbout = QuestionWordings::key(about);
        m_records[seen->frame].append(record);
        --seen->budget;
        if (m_report)
            ++m_report->questions;
    }

    // ---- is there one? ----------------------------------------------------------

    void presence()
    {
        // How often class b is there when class a is.
        QHash<QPair<QString, QString>, int> together;
        QHash<QString, int> images;
        for (const Seen &seen : std::as_const(m_seen)) {
            const QStringList there = seen.objects.keys();
            for (const QString &a : there) {
                ++images[a];
                for (const QString &b : there)
                    together[{a, b}] += a != b ? 1 : 0;
            }
        }

        struct Candidates
        {
            const LabelClass *label = nullptr;
            QVector<int> yes;     // indices into m_seen
            QVector<int> no;      // the most misleading first
        };
        QVector<Candidates> all;
        for (const Class &one : std::as_const(m_classes)) {
            Candidates candidates;
            candidates.label = one.label;
            QVector<QPair<double, int>> no;
            for (int i = 0; i < m_seen.size(); ++i) {
                const Seen &seen = m_seen.at(i);
                if (seen.unsure.contains(one.name))
                    continue;
                if (countOf(seen, one.name) > 0) {
                    candidates.yes.append(i);
                    continue;
                }
                // The more often the class comes with what is on the image, the
                // likelier a model is to imagine it there.
                double expected = 0.0;
                for (auto it = seen.objects.constBegin(); it != seen.objects.constEnd(); ++it)
                    expected = std::max(expected, double(together.value({it.key(), one.name})) / images.value(it.key(), 1));
                no.append({expected, i});
            }
            if (candidates.yes.isEmpty())
                continue;   // only in another part of the set
            if (no.isEmpty()) {
                if (m_report && !m_report->alwaysPresent.contains(one.label->trainingName()))
                    m_report->alwaysPresent.append(one.label->trainingName());
                continue;
            }
            shuffle(&candidates.yes);
            shuffle(&no);
            std::stable_sort(no.begin(), no.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
            // Half of them misleading, half any: a model must also get the easy
            // ones right.
            QVector<int> hard;
            for (const auto &entry : std::as_const(no))
                hard.append(entry.second);
            QVector<int> any = hard;
            shuffle(&any);
            QSet<int> taken;
            for (int k = 0; k < hard.size(); ++k) {
                for (int i : {hard.at(k), any.at(k)}) {
                    if (!taken.contains(i)) {
                        taken.insert(i);
                        candidates.no.append(i);
                    }
                }
            }
            all.append(candidates);
        }

        // Always in pairs, one of each, so that they come out equal whatever stops
        // the round. Two per image at most: other questions want room too.
        constexpr int kPerImage = 2;
        QVector<int> asked(m_seen.size(), 0);
        const auto takeFree = [&](QVector<int> *from) {
            while (!from->isEmpty()) {
                const int i = from->takeFirst();
                if (asked.at(i) < kPerImage && m_seen.at(i).budget > 0)
                    return i;
            }
            return -1;
        };
        bool more = true;
        while (more) {
            more = false;
            shuffle(&all);
            for (Candidates &candidates : all) {
                const int yes = takeFree(&candidates.yes);
                const int no = yes < 0 ? -1 : takeFree(&candidates.no);
                if (yes < 0 || no < 0) {
                    candidates.yes.clear();
                    candidates.no.clear();
                    continue;
                }
                const QString language = languageFor({candidates.label});
                if (language.isEmpty()) {
                    candidates.yes.clear();
                    continue;
                }
                for (const auto &[i, answer] : {std::pair{yes, true}, std::pair{no, false}}) {
                    ask(&m_seen[i], BoxQuestion::Present, language, about(BoxQuestion::Present, language, candidates.label),
                        yesNo(answer, language));
                    ++asked[i];
                }
                more = true;
            }
        }
    }

    // ---- choosing evenly over the answers ------------------------------------------

    // Picks at most one candidate per image so that the answers come up as evenly
    // as they can: the rarest answers choose first, everyone up to an even share,
    // and what they leave over goes to the others. The commonest answer may then
    // still stand out, which would make it a good guess, so it is cut down to the
    // second. One answer alone teaches nothing and gives no questions at all.
    template<typename Candidate>
    QVector<Candidate> evenly(QMap<QString, QVector<Candidate>> byAnswer)
    {
        QVector<QVector<Candidate>> lists;
        for (QVector<Candidate> &list : byAnswer) {
            shuffle(&list);
            lists.append(list);
        }
        std::stable_sort(lists.begin(), lists.end(),
                         [](const auto &a, const auto &b) { return a.size() < b.size(); });
        QSet<int> images;
        for (int k = 0; k < lists.size(); ++k) {
            const qsizetype share = std::max<qsizetype>(1, (m_seen.size() - images.size()) / (lists.size() - k));
            QVector<Candidate> chosen;
            for (const Candidate &candidate : std::as_const(lists[k])) {
                if (chosen.size() >= share)
                    break;
                if (images.contains(candidate.seen) || m_seen.at(candidate.seen).budget <= 0)
                    continue;
                images.insert(candidate.seen);
                chosen.append(candidate);
            }
            lists[k] = chosen;
        }
        std::stable_sort(lists.begin(), lists.end(),
                         [](const auto &a, const auto &b) { return a.size() > b.size(); });
        QVector<Candidate> result;
        if (lists.size() < 2)
            return result;
        lists[0].resize(lists.at(1).size());
        for (const QVector<Candidate> &list : std::as_const(lists))
            result += list;
        return result;
    }

    struct Pick
    {
        int seen = -1;
        const LabelClass *label = nullptr;
        QString answer;
    };

    void counting()
    {
        QMap<QString, QVector<Pick>> byAnswer;
        for (int i = 0; i < m_seen.size(); ++i) {
            const Seen &seen = m_seen.at(i);
            for (const Class &one : std::as_const(m_classes)) {
                const int n = countOf(seen, one.name);
                if (one.label->isCountable() && !seen.unsure.contains(one.name) && n <= kMostCounted)
                    byAnswer[QString::number(n)].append({i, one.label, QString::number(n)});
            }
        }
        for (const Pick &pick : evenly(byAnswer)) {
            const QString language = languageFor({pick.label});
            if (!language.isEmpty())
                ask(&m_seen[pick.seen], BoxQuestion::Count, language, about(BoxQuestion::Count, language, pick.label), pick.answer);
        }
    }

    // ---- left or right --------------------------------------------------------------

    void sides()
    {
        struct Pair
        {
            int seen;
            const LabelClass *left;
            const LabelClass *right;
            QString language;
        };
        QVector<Pair> pairs;
        for (int i = 0; i < m_seen.size(); ++i) {
            if (m_seen.at(i).budget <= 0)
                continue;
            // "The bus" has to be the only one, or nobody knows which is meant.
            QVector<QPair<const LabelClass *, Box>> single;
            for (const Class &one : std::as_const(m_classes)) {
                if (countOf(m_seen.at(i), one.name) == 1 && !m_seen.at(i).unsure.contains(one.name))
                    single.append({one.label, m_seen.at(i).objects.value(one.name).first().box});
            }
            QVector<Pair> here;
            for (int a = 0; a < single.size(); ++a) {
                for (int b = 0; b < single.size(); ++b) {
                    if (single.at(a).second.xmax + kGap < single.at(b).second.xmin)
                        here.append({i, single.at(a).first, single.at(b).first, QString()});
                }
            }
            if (here.isEmpty())
                continue;
            Pair pair = here.at(below(int(here.size())));
            pair.language = languageFor({pair.left, pair.right});
            if (!pair.language.isEmpty())
                pairs.append(pair);
        }
        shuffle(&pairs);
        // Six forms in turn: yes and no for each side, then the open question with
        // either answer. Two that follow each other have opposite answers, so an
        // even number of them is balanced.
        pairs.resize(pairs.size() - pairs.size() % 2);
        for (int k = 0; k < pairs.size(); ++k) {
            const Pair &pair = pairs.at(k);
            Seen &seen = m_seen[pair.seen];
            const int form = k % 6;
            const bool leftFirst = form == 0 || form == 1 || form == 4;
            const LabelClass *first = leftFirst ? pair.left : pair.right;
            const LabelClass *second = leftFirst ? pair.right : pair.left;
            const QString &language = pair.language;
            const bool open = form >= 4;
            QString question = worded(open ? BoxQuestion::Side : BoxQuestion::SideYesNo, language);
            question.replace(QLatin1String("{first}"), nameOf(first, language));
            question.replace(QLatin1String("{second}"), nameOf(second, language));
            QString answer;
            if (open) {
                answer = sideWord(leftFirst, language);
                if (language == QLatin1String("hi"))
                    answer += QStringLiteral(" ओर");
            } else {
                const bool yes = form == 0 || form == 2;
                const bool askLeft = leftFirst == yes;
                question.replace(QLatin1String("{side}"), sideWord(askLeft, language));
                answer = yesNo(yes, language);
            }
            ask(&seen, open ? BoxQuestion::Side : BoxQuestion::SideYesNo, language, question, answer);
        }
    }

    // ---- where in the image ------------------------------------------------------------

    void places()
    {
        QMap<QString, QVector<Pick>> byAnswer;
        for (int i = 0; i < m_seen.size(); ++i) {
            const Seen &seen = m_seen.at(i);
            for (const Class &one : std::as_const(m_classes)) {
                if (countOf(seen, one.name) != 1 || seen.unsure.contains(one.name))
                    continue;
                const Box box = seen.objects.value(one.name).first().box;
                const double centre = (box.xmin + box.xmax) / 2.0;
                const QString place = box.xmax < 0.5 && centre < 0.33       ? QStringLiteral("left")
                                      : box.xmin > 0.5 && centre > 0.67     ? QStringLiteral("right")
                                      : centre > 0.42 && centre < 0.58 && box.xmax - box.xmin < 0.5
                                                && std::abs((box.ymin + box.ymax) / 2.0 - 0.5) < 0.25
                                          ? QStringLiteral("middle") : QString();
                if (!place.isEmpty())
                    byAnswer[place].append({i, one.label, place});
            }
        }
        for (const Pick &pick : evenly(byAnswer)) {
            const QString language = languageFor({pick.label});
            if (language.isEmpty())
                continue;
            const bool hindi = language == QLatin1String("hi");
            const QString answer = pick.answer == QLatin1String("left")
                                       ? (hindi ? QStringLiteral("बाईं ओर") : QStringLiteral("on the left"))
                                   : pick.answer == QLatin1String("right")
                                       ? (hindi ? QStringLiteral("दाईं ओर") : QStringLiteral("on the right"))
                                       : (hindi ? QStringLiteral("बीच में") : QStringLiteral("in the middle"));
            ask(&m_seen[pick.seen], BoxQuestion::Place, language, about(BoxQuestion::Place, language, pick.label), answer);
        }
    }

    // ---- what is there -------------------------------------------------------------------

    void listing()
    {
        QMap<QString, QVector<Pick>> byAnswer;
        for (int i = 0; i < m_seen.size(); ++i) {
            const Seen &seen = m_seen.at(i);
            if (seen.objects.isEmpty() || !seen.unsure.isEmpty())
                continue;
            const QString answer = seen.objects.keys().join(QLatin1Char('\n'));
            byAnswer[answer].append({i, nullptr, answer});
        }
        for (const Pick &pick : evenly(byAnswer)) {
            QVector<const LabelClass *> there;
            for (const Class &one : std::as_const(m_classes)) {
                if (countOf(m_seen.at(pick.seen), one.name) > 0)
                    there.append(one.label);
            }
            const QString language = languageFor(there);
            if (language.isEmpty())
                continue;
            QStringList names;
            for (const LabelClass *label : std::as_const(there))
                names.append(label->trainingName(language));
            ask(&m_seen[pick.seen], BoxQuestion::List, language, worded(BoxQuestion::List, language),
                names.join(QStringLiteral(", ")));
        }
    }

    // ---- "the car on the left" ---------------------------------------------------------------

    void phrases()
    {
        if (!m_options.languages.contains(QLatin1String("en")))
            return;   // in Hindi the words depend on the gender of the noun
        struct Found
        {
            int seen;
            QString phrase;
            Object object;
        };
        QVector<Found> left;
        QVector<Found> right;
        for (int i = 0; i < m_seen.size(); ++i) {
            QVector<Found> lefts;
            QVector<Found> rights;
            for (const Class &one : std::as_const(m_classes)) {
                QVector<Object> objects = m_seen.at(i).objects.value(one.name);
                if (objects.size() < 2 || m_seen.at(i).unsure.contains(one.name))
                    continue;
                std::sort(objects.begin(), objects.end(), [](const Object &a, const Object &b) {
                    return a.box.xmin + a.box.xmax < b.box.xmin + b.box.xmax;
                });
                const bool two = objects.size() == 2;
                const QString name = one.label->trainingName();
                // Outermost by its whole width, not just by its middle.
                double others = 1.0;
                for (int k = 1; k < objects.size(); ++k)
                    others = std::min(others, objects.at(k).box.xmin);
                if (objects.first().box.xmax + kGap < others) {
                    lefts.append({i, two ? QStringLiteral("%1 on the left").arg(name)
                                         : QStringLiteral("leftmost %1").arg(name), objects.first()});
                }
                others = 0.0;
                for (int k = 0; k + 1 < objects.size(); ++k)
                    others = std::max(others, objects.at(k).box.xmax);
                if (others + kGap < objects.last().box.xmin) {
                    rights.append({i, two ? QStringLiteral("%1 on the right").arg(name)
                                          : QStringLiteral("rightmost %1").arg(name), objects.last()});
                }
            }
            if (!lefts.isEmpty())
                left.append(lefts.at(below(int(lefts.size()))));
            if (!rights.isEmpty())
                right.append(rights.at(below(int(rights.size()))));
        }
        shuffle(&left);
        shuffle(&right);
        const int each = int(std::min(left.size(), right.size()));
        for (int k = 0; k < each; ++k) {
            for (const Found &found : {left.at(k), right.at(k)}) {
                Seen &seen = m_seen[found.seen];
                Record record;
                record.task = Task::Refer;
                record.phrase = QStringLiteral("the ") + found.phrase;
                record.madeAbout = QStringLiteral("phrase");
                Object object;
                object.label = record.phrase;
                object.box = found.object.box;
                record.objects = {object};
                m_records[seen.frame].append(record);
                if (m_report)
                    ++m_report->phrases;
            }
        }
    }

    const Options::FromBoxes &m_options;
    const QuestionWordings &m_wordings;
    std::mt19937 m_rng;
    BoxQuestionReport *m_report;
    QVector<Class> m_classes;
    QVector<Seen> m_seen;
    QMap<int, QVector<Record>> m_records;
};

} // namespace

QMap<int, QVector<Record>> recordsFromBoxes(const QMap<int, Frame> &content, const QList<int> &frames,
                                            const LabelSchema &schema, const DatasetClasses &classes,
                                            const Options::FromBoxes &options,
                                            const QuestionWordings &wordings, quint32 seed,
                                            BoxQuestionReport *report)
{
    if (!options.any())
        return {};
    return Maker(content, frames, schema, classes, options, wordings, seed, report).make();
}

} // namespace Vlm
