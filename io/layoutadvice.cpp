#include "layoutadvice.h"

#include "splitplanner.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace {

using Names = QMap<int, QString>;

QRegularExpression rx(const char *pattern, QRegularExpression::PatternOptions more = {})
{
    return QRegularExpression(QString::fromUtf8(pattern),
                              QRegularExpression::UseUnicodePropertiesOption | QRegularExpression::CaseInsensitiveOption | more);
}

// "number four", "zero stands for": as figures, where a word can be nothing else.
QString withFigures(QString text)
{
    static const QStringList kWords{"zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine"};
    static const QRegularExpression said = rx("\\b(?:(class|number|id|label)\\s+)?(zero|one|two|three|four|five|six|seven|eight|nine)\\b"
                                              "(?=(\\s+(?:is|are|means|stands|marks|=|for)\\b)?)");
    static const QRegularExpression after = rx("\\b(?:is|as|are|means|=)\\s+(zero|one|two|three|four|five|six|seven|eight|nine)\\b(?!\\s+\\p{L})");
    for (int start = 0;;) {
        const QRegularExpressionMatch match = said.match(text, start);
        if (!match.hasMatch())
            break;
        start = int(match.capturedEnd());
        if (match.captured(1).isEmpty() && match.captured(3).isEmpty())
            continue;
        const QString figure = QString::number(kWords.indexOf(match.captured(2).toLower()));
        text.replace(match.capturedStart(2), match.capturedLength(2), figure);
        start = int(match.capturedStart(2)) + 1;
    }
    for (int start = 0;;) {
        const QRegularExpressionMatch match = after.match(text, start);
        if (!match.hasMatch())
            break;
        text.replace(match.capturedStart(1), match.capturedLength(1), QString::number(kWords.indexOf(match.captured(1).toLower())));
        start = int(match.capturedStart(1)) + 1;
    }
    return text;
}

// A name as it stands in a sentence, without what belongs to the sentence. Empty when it is none.
QString cleaned(QString name)
{
    static const QRegularExpression before = rx("^(?:(?:an?|the|class(?:es)?|named?|called|label(?:led)?|id|ids|is|are|and|or|be|should be called|should be|means?|stands? for|marks?|we|"
                                                "labelled|marked|have|to|as)\\s+)+");
    static const QRegularExpression behind = rx("(?:\\s+(?:is|are|as|and|or|means?|was|were|with|in|on|for|class|number|id|please|please\\.))+$");
    static const QRegularExpression edges = rx("^[\\s'\"`*_(\\[{|:;,.=-]+|[\\s'\"`*_)\\]}|:;,.=-]+$");
    static const QSet<QString> kNoName{"id", "ids", "name", "names", "meaning", "class", "classes", "nc", "number", "label", "labels", "images", "image", "px", "mm", "cm", "m",
                                       "fps", "hz", "pm", "am", "bit", "bits", "x", "to", "of", "at", "by", "from", "kinds", "folders", "folder", "files", "file", "pictures",
                                       "frames", "photos", "version", "v", "gb", "mb", "km", "percent", "degrees", "and", "or", "use", "take", "empty", "the", "a", "an", "it"};
    for (int i = 0; i < 3; ++i) {
        name.remove(edges);
        name.remove(before);
        name.remove(behind);
    }
    name = name.simplified();
    static const QRegularExpression letters = rx("\\p{L}");
    if (kNoName.contains(name.toLower()) || !name.contains(letters) || name.size() > 60 || name.count(QLatin1Char(' ')) > 4)
        return QString();
    return name;
}

bool counts(const Names &names)
{
    if (names.size() < 2 || names.firstKey() > 1)
        return false;
    return names.lastKey() - names.firstKey() + 1 == names.size();
}

// Every hit of a pattern with the groups "n" and "t". A number that is named twice in two
// ways takes the pattern's word away.
Names hits(const QString &text, const QRegularExpression &pattern)
{
    Names found;
    for (auto it = pattern.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        const QString name = cleaned(match.captured(QStringLiteral("t")));
        if (name.isEmpty())
            continue;
        const int number = match.captured(QStringLiteral("n")).toInt();
        if (found.contains(number) && found.value(number).compare(name, Qt::CaseInsensitive) != 0)
            return {};
        found.insert(number, name);
    }
    return found;
}

// "names: [a, b]", "classes = ['a', 'b']", and a list of lines "- a" under names.
Names listed(const QString &text)
{
    static const QRegularExpression inLine = rx("\\b(?:names|classes|labels|class_names|categories)\\b[\"']?\\s*[:=]\\s*[\\[(]([^\\])]{2,20000})[\\])]");
    static const QRegularExpression below = rx("^[ \\t]*[\"']?(?:names|classes|labels|class_names)[\"']?[ \\t]*:[ \\t]*\\n((?:[ \\t]*-[ \\t]+.+(?:\\n|$)){2,})", QRegularExpression::MultilineOption);
    // "... the classes a, b, c and d, numbered from 0 in this order"
    static const QRegularExpression told = rx("\\b(?:classes|kinds|categories)\\b([^.:]*:)?\\s+([^.]{5,2000}?)[.,;]?\\s*(?:\\(|which are\\s+)?(?:numbered|counted|counting)\\s+from\\s+(?:0|1|zero|one)\\b");
    static const QRegularExpression ordered = rx("\\b(?:order of (?:their )?numbers?|numbered|counted) from (0|1|zero|one)\\b[^:.]*:\\s*([^.]{5,2000})");
    Names names;
    const auto take = [&names](const QStringList &parts, int first) {
        for (const QString &part : parts) {
            const QString name = cleaned(part);
            if (name.isEmpty()) {
                names.clear();
                return;
            }
            names.insert(first + int(names.size()), name);
        }
    };
    static const QRegularExpression between = rx("\\s*,\\s*(?:and\\s+)?|\\s+and\\s+");
    if (const auto match = inLine.match(text); match.hasMatch() && !match.captured(1).contains(QLatin1Char(':')))
        take(match.captured(1).split(QLatin1Char(','), Qt::SkipEmptyParts), 0);
    else if (const auto match = below.match(text); match.hasMatch()) {
        QStringList parts;
        for (const QString &line : match.captured(1).split(QLatin1Char('\n'), Qt::SkipEmptyParts))
            parts << line.trimmed().mid(1);
        take(parts, 0);
    } else if (const auto match = ordered.match(text); match.hasMatch()) {
        const QString first = match.captured(1).toLower();
        take(match.captured(2).split(between, Qt::SkipEmptyParts), first == QLatin1String("1") || first == QLatin1String("one") ? 1 : 0);
    } else if (const auto match = told.match(text); match.hasMatch()) {
        const bool fromOne = match.captured().endsWith(QLatin1Char('1')) || match.captured().endsWith(QLatin1String("one"), Qt::CaseInsensitive);
        take(match.captured(2).split(between, Qt::SkipEmptyParts), fromOne ? 1 : 0);
    }
    return names.size() >= 2 ? names : Names();
}

// One clause of a sentence after the other.
QStringList clauses(const QString &words)
{
    static const QRegularExpression between = rx("[;.!?\\n]+\\s*|,\\s+|\\s+(?:and|but)\\s+");
    return words.split(between, Qt::SkipEmptyParts);
}

} // namespace

namespace LayoutAdvice {

QMap<int, QString> classNamesIn(const QString &given, bool anyNumbers)
{
    const QString text = withFigures(given.left(200000));
    if (const Names names = listed(text); !names.isEmpty())
        return names;

#define NAME "(?<t>\\p{L}[\\p{L}\\p{M}'/_ -]{0,58}?\\d{0,3})"
#define END "(?=\\s*(?:$|[\\n,;|.)}\\]\"'=]|\\band\\b|\\s\\(?\\d+\\s*(?:[-=:)]|\\p{L})))"
    static const QList<QRegularExpression> patterns{
        // 0: person | (0) person | 0 = person | 0-person | 0 -> person | "0": "person" | |0|person|
        rx("(?:^|[\\s,;(\\[{|\"'])(?<n>\\d{1,4})[\"']?\\s*(?:->|=>|\\)|[-=:;|]|\\.(?=\\s))\\s*[\"']?" NAME END, QRegularExpression::MultilineOption),
        // person: 0 | person=0 | person -> 0
        rx("(?:^|[\\s,;(\\[{|\"'])" NAME "[\"']?\\s*(?:->|=>|[=:|])\\s*(?:class\\s+)?(?<n>\\d{1,4})(?![\\d.]*\\d)\\b(?!\\s*[-=:]\\s*\\p{L})", QRegularExpression::MultilineOption),
        // 0 is a person | 0 means person | class 0 stands for a person | 0 marks people
        rx("(?:^|\\s|\\()(?<n>\\d{1,4})\\s+(?:is|are|means?|stands? for|marks?|should be(?: called)?|to)\\s+(?:called\\s+)?" NAME END, QRegularExpression::MultilineOption),
        // person is 0 | apples as 0
        rx("(?:^|[\\s,;(:])" NAME "\\s+(?:is|are|as|means|has)\\s+(?:class\\s+|number\\s+|id\\s+)?(?<n>\\d{1,4})\\b(?!\\s*[-=:.]\\s*\\d)", QRegularExpression::MultilineOption),
        // person (0) | scratches (class 0)
        rx("(?:^|[\\s,;:])" NAME "\\s*\\((?:class\\s+|id\\s+)?(?<n>\\d{1,4})\\)", QRegularExpression::MultilineOption),
        // 0 person, 1 rider: at the start of a line or after a comma, or after "class"
        rx("(?:^\\s*|[,;:]\\s*|\\band\\s+|\\bclass\\s+)(?<n>\\d{1,4})\\s+" NAME END, QRegularExpression::MultilineOption),
    };
#undef NAME
#undef END
    Names best;
    for (const QRegularExpression &pattern : patterns) {
        const Names names = hits(text, pattern);
        if (names.size() > best.size() && (anyNumbers || counts(names)))
            best = names;
        else if (anyNumbers && !best.isEmpty()) {
            for (auto it = names.constBegin(); it != names.constEnd(); ++it) {
                if (!best.contains(it.key()))
                    best.insert(it.key(), it.value());
            }
        }
    }
    return best;
}

QMap<int, QString> checkedAnswer(const QString &answer, const QString &text)
{
    static const QRegularExpression line = rx("^\\s*(?<n>\\d{1,4})\\s*[=:]\\s*(?<t>.+?)\\s*$", QRegularExpression::MultilineOption);
    Names names;
    const QString where = text.toCaseFolded();
    for (auto it = line.globalMatch(answer); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        const QString name = cleaned(match.captured(QStringLiteral("t")));
        if (name.isEmpty() || names.contains(match.captured(QStringLiteral("n")).toInt()))
            continue;
        // "cow" for "cows": every word has to begin like one of the text.
        bool borne = true;
        for (const QString &word : name.toCaseFolded().split(QLatin1Char(' '), Qt::SkipEmptyParts))
            borne = borne && where.contains(word.size() > 4 ? word.left(word.size() - 2) : word);
        if (borne)
            names.insert(match.captured(QStringLiteral("n")).toInt(), name);
    }
    return names;
}

QStringList textFilesIn(const FolderScan &scan, const DatasetSource &source)
{
    static const QRegularExpression likely = rx("(read.?me|class|label|categor|names|legend|about|descri|info|annotation|notes)");
    static const QSet<QString> kEndings{"txt", "md", "names", "csv", "yaml", "yml", "rst", "html", "htm", ""};
    QSet<QString> labelFolders;
    for (const QString &one : source.files)
        labelFolders.insert(one);
    // From the folder itself down to the labels: a folder of images can hold a million files.
    QStringList folders{QString()};
    for (const QString &one : source.files.mid(0, 40)) {
        for (QString up = DatasetPath::folderOf(one); !up.isEmpty(); up = DatasetPath::folderOf(up)) {
            if (!folders.contains(up) && !labelFolders.contains(up))
                folders.append(up);
        }
    }
    if (labelFolders.contains(QString()))
        folders.removeAll(QString());
    std::stable_sort(folders.begin(), folders.end(), [](const QString &a, const QString &b) { return a.count(QLatin1Char('/')) < b.count(QLatin1Char('/')); });
    QStringList first;
    QStringList rest;
    for (const QString &folder : folders.mid(0, 12)) {
        const QFileInfoList files = QDir(scan.absolute(folder)).entryInfoList(QDir::Files, QDir::Name);
        for (const QFileInfo &file : files) {
            if (file.size() == 0 || file.size() > 200000 || !kEndings.contains(file.suffix().toLower()))
                continue;
            (file.completeBaseName().contains(likely) ? first : rest).append(file.absoluteFilePath());
        }
    }
    return (first + rest).mid(0, 12);
}

Wish understood(const QString &words, const QStringList &versions, const QString &labelFolder, const QVector<SeriesChoice> &recordings)
{
    Wish wish;
    static const QRegularExpression emptyOnes = rx("\\b(?:empty|blank)\\b|\\b(?:without|no)\\s+(?:any\\s+)?(?:box(?:es)?|labels?|objects?)\\b(?=.*\\b(?:mean|there|nothing|nobody|is|are|have)\\b)");
    static const QRegularExpression notYet = rx("\\b(?:not|n't|nobody|no one|never)\\b.{0,30}\\b(?:yet|label(?:l?ed)?|done|annotated|looked|finished|checked)\\b|\\b(?:unlabel(?:l?ed)|unfinished|to ?do|still to)\\b");
    static const QRegularExpression nothing = rx("\\b(?:nothing|nobody|no ?one|no (?:objects?|people|persons?)|background|negatives?)\\b");
    if (emptyOnes.match(words).hasMatch()) {
        if (notYet.match(words).hasMatch())
            wish.emptyIsNothing = false;
        else if (nothing.match(words).hasMatch())
            wish.emptyIsNothing = true;
    }

    // ---- which images --------------------------------------------------------
    static const QRegularExpression against = rx("\\b(?:not|no|never|without|instead of|rather than|n't|except)\\b");
    static const QList<QPair<QString, QRegularExpression>> kinds{
        {QStringLiteral("infrared"), rx("(?:^|[_\\-/ ])(?:ir|infra ?red|thermal|lwir|flir|nir)(?:$|[_\\-/ \\d])")},
        {QStringLiteral("colour"), rx("(?:^|[_\\-/ ])(?:rgb|colou?rs?|visible|vis|bgr)(?:$|[_\\-/ \\d])")}};
    const auto isNamed = [&](const QString &version, const QString &clause) -> int {    // where, or -1
        QStringList called{version, version.section(QLatin1Char('/'), -1)};
        if (version == QLatin1String("."))
            called = {labelFolder, QStringLiteral("beside the labels"), QStringLiteral("next to the labels"), QStringLiteral("with the labels")};
        for (const QString &name : std::as_const(called)) {
            if (name.isEmpty())
                continue;
            const QRegularExpression whole(QStringLiteral("(?<![\\w])%1(?![\\w])").arg(QRegularExpression::escape(name)),
                                           QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
            if (const auto match = whole.match(clause); match.hasMatch())
                return int(match.capturedStart());
        }
        static const QRegularExpression kindSaid = rx("\\b(infra ?red|thermal|ir|colou?rs?|visible|rgb)\\b");
        const auto said = kindSaid.match(clause);
        if (said.hasMatch()) {
            const QString word = QLatin1Char(' ') + said.captured(1) + QLatin1Char(' ');
            for (const auto &[kind, pattern] : kinds) {
                if (pattern.match(word).hasMatch() && pattern.match(version.section(QLatin1Char('/'), -1)).hasMatch())
                    return int(said.capturedStart());
            }
        }
        return -1;
    };
    QSet<QString> refused;
    for (const QString &clause : clauses(words)) {
        for (const QString &version : versions) {
            const int at = isNamed(version, clause);
            if (at < 0)
                continue;
            const auto no = against.match(clause);
            if (no.hasMatch() && no.capturedStart() < at)
                refused.insert(version);
            else if (wish.version.isEmpty())
                wish.version = version;
        }
    }
    if (wish.version.isEmpty() && !refused.isEmpty() && versions.size() - refused.size() == 1) {
        for (const QString &version : versions) {
            if (!refused.contains(version))
                wish.version = version;    // "not the raw ones", and there is only one other
        }
    }

    // ---- recordings ------------------------------------------------------------
    static const QRegularExpression apart = rx("\\b(?:single|separate|independent|unrelated)\\s+(?:photos?|images?|pictures?)\\b|\\bno recordings?\\b|\\bnot (?:a )?(?:videos?|recordings?)\\b");
    static const QRegularExpression byFolder = rx("\\b(?:each|every|one|a|per)\\s+(?:sub)?folder\\b.*\\b(?:recording|video|drive|sequence|session|clip)s?\\b|\\b(?:recording|video|drive|sequence|session|clip)s?\\b.*\\b(?:each|every|own|per|one)\\s+(?:sub)?folder\\b");
    const auto choose = [&](SeriesRule::Kind kind) {
        for (const SeriesChoice &choice : recordings) {
            if (choice.rule.kind == kind) {
                wish.series = choice.rule;
                return;
            }
        }
    };
    if (apart.match(words).hasMatch())
        choose(SeriesRule::Kind::Alone);
    else if (byFolder.match(words).hasMatch())
        choose(SeriesRule::Kind::Folder);

    // ---- names -------------------------------------------------------------------
    // Without the words that were about something else, so that "use ir" is no name.
    QString rest = words;
    static const QRegularExpression aboutImages = rx("(?:^|[,;.]\\s*|\\s+and\\s+)(?:please\\s+)?(?:do not\\s+|don't\\s+)?(?:use|take|i (?:want|need)|the (?:right )?(?:images|pictures))\\b[^,;.]*");
    rest.replace(aboutImages, QStringLiteral(", "));
    // "call class 2 forklift", "rename 7 to dog", "the last one, 8, is an animal"
    static const QRegularExpression called = rx("\\b(?:call|rename|name)\\s+(?:class\\s+|number\\s+)?(\\d{1,4})\\s+(?:to\\s+|as\\s+)?(\\p{L}[\\p{L} _-]*)");
    static const QRegularExpression aside = rx(",\\s*(\\d{1,4}),\\s*(is|are|means?)\\b");
    rest.replace(aside, QStringLiteral(", \\1 \\2"));
    rest = withFigures(rest);
    rest.replace(called, QStringLiteral("\\1 = \\2"));
    wish.classNames = classNamesIn(rest, true);
    return wish;
}

QVector<SeriesChoice> recordingChoices(const ImportedDataset &dataset)
{
    const QStringList &names = dataset.imageFileNames;
    const int n = int(names.size());
    QVector<SeriesChoice> choices;
    if (n == 0)
        return choices;
    choices.append({SeriesRule(), recordingsIn(names), QString()});

    const auto countOf = [&](const SeriesRule &rule, QSet<QString> *lastNames) {
        QSet<QString> series;
        for (const QString &name : names) {
            const QString one = rule.placeOf(QLatin1Char('/') + name).series;
            series.insert(one);
            if (lastNames)
                lastNames->insert(one.section(QLatin1Char('/'), -1));
        }
        return int(series.size());
    };
    // Folders: from the images upwards, as long as there are several.
    const int deepest = int(names.first().count(QLatin1Char('/')));
    int before = -1;
    for (int above = 0; above < std::max(1, deepest); ++above) {
        SeriesRule rule;
        rule.kind = SeriesRule::Kind::Folder;
        rule.above = above;
        QSet<QString> lastNames;
        const int count = countOf(rule, &lastNames);
        if (count < 2 || count == n)
            continue;
        // rec1/images and rec2/images are the same division as rec1 and rec2, and less well named.
        if (count == before) {
            if (lastNames.size() > 1 && choices.last().example == QLatin1String("*"))
                choices.removeLast();
            else
                continue;
        }
        before = count;
        const QString example = rule.placeOf(QLatin1Char('/') + names.first()).series.section(QLatin1Char('/'), -1);
        choices.append({rule, count, lastNames.size() > 1 ? example : QStringLiteral("*")});
    }
    for (SeriesChoice &choice : choices) {
        if (choice.example == QLatin1String("*"))
            choice.example = choice.rule.placeOf(QLatin1Char('/') + names.first()).series.mid(1);
    }
    // One number in the name.
    static const QRegularExpression digits(QStringLiteral("\\d+"));
    const QString sample = DatasetPath::stemOf(names.first());
    for (int number = 0; number < std::min(8, int(sample.count(digits))); ++number) {
        SeriesRule rule;
        rule.kind = SeriesRule::Kind::Name;
        rule.number = number;
        const int count = countOf(rule, nullptr);
        if (count * 2 > n || std::any_of(choices.cbegin(), choices.cend(), [&](const SeriesChoice &c) { return c.recordings == count; }))
            continue;
        choices.append({rule, count, rule.placeOf(QLatin1Char('/') + names.first()).series.section(QLatin1Char('/'), -1)});
    }
    if (n > 1) {
        SeriesRule alone;
        alone.kind = SeriesRule::Kind::Alone;
        choices.append({alone, n, QString()});
    }
    return choices;
}

} // namespace LayoutAdvice
