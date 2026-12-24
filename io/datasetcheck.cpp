#include "datasetcheck.h"

#include "frameexporter.h"
#include "imagelikeness.h"
#include "imageparts.h"
#include "parallelfor.h"
#include "vlmdataset.h"

#include "../core/project.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <vector>

namespace DatasetCheck {

namespace {

constexpr int kFewImages = 256;       // PaliGemma's own small-data experiments start here
constexpr int kFewHeldOut = 30;
constexpr int kFewObjects = 50;       // of a class, to learn it from
constexpr int kCrowded = 50;          // objects in one answer: Qwen's makers warn of more

QString number(qint64 n)
{
    return QLocale(QLocale::English).toString(n);
}

// "1 image is ...", "12 images are ...".
QString counted(qint64 n, const char *one, const char *many)
{
    return n == 1 ? QString::fromUtf8(one) : QString::fromUtf8(many).arg(number(n));
}

QString percent(double share)
{
    const double p = share * 100.0;
    return p > 0.0 && p < 1.0 ? QStringLiteral("under 1%") : QStringLiteral("%1%").arg(std::lround(p));
}

QString someOf(const QStringList &names)
{
    const QString list = QStringList(names.mid(0, 12)).join(QStringLiteral(", "));
    return names.size() <= 12 ? list : QStringLiteral("%1 and %2 more").arg(list).arg(names.size() - 12);
}

QList<int> sorted(const QSet<int> &frames)
{
    QList<int> list(frames.begin(), frames.end());
    std::sort(list.begin(), list.end());
    return list;
}

double overlap(const Vlm::Box &a, const Vlm::Box &b)
{
    const double w = std::min(a.xmax, b.xmax) - std::max(a.xmin, b.xmin);
    const double h = std::min(a.ymax, b.ymax) - std::max(a.ymin, b.ymin);
    if (w <= 0.0 || h <= 0.0)
        return 0.0;
    const double both = w * h;
    return both / ((a.xmax - a.xmin) * (a.ymax - a.ymin) + (b.xmax - b.xmin) * (b.ymax - b.ymin) - both);
}

class Checker
{
public:
    Checker(const Project &project, const Options &options)
        : m_project(project), m_options(options), m_model(options.model),
          m_size(options.imageSize > 0 ? options.imageSize : VlmModels::defaultImageSize(options.model))
    {
        m_options.exporting.vlm.imageSize = m_size;
    }

    Result run()
    {
        if (!m_project.hasSource()) {
            m_result.error = QStringLiteral("Open images or a video first.");
            return m_result;
        }
        const bool built = buildVlmDataset(m_project, m_options.exporting, m_model, &m_data, &m_result.error);
        if (!built && m_data.content.isEmpty() && m_data.talks.isEmpty())
            return m_result;
        m_result.ok = true;
        m_result.images = int(m_data.frames.size() - m_data.parts.size());
        m_result.parts = int(m_data.parts.size());
        m_result.split = m_data.plan.record;
        for (int i = 0; i < m_data.frames.size(); ++i)
            m_part.insert(m_data.frames.at(i), m_data.plan.parts.value(i, DatasetPart::Train));

        // What is looked at below are whole images; their parts only count as samples.
        for (auto it = m_data.parts.constBegin(); it != m_data.parts.constEnd(); ++it)
            m_data.content.remove(it.key());

        if (!built)
            add(QStringLiteral("nothing"), Level::Problem, QStringLiteral("There is nothing to train on"), m_result.error);
        m_result.error.clear();
        samples();
        leftOut();
        unfinished();
        parts();
        classes();
        boxes();
        texts();
        answers();
        if (m_options.compareImages && !m_project.isVideoSource() && !images()) {
            m_result.ok = false;
            m_result.error = QStringLiteral("Check cancelled.");
            return m_result;
        }
        std::stable_sort(m_result.findings.begin(), m_result.findings.end(),
                         [](const Finding &a, const Finding &b) { return a.level < b.level; });
        return m_result;
    }

private:
    Finding &add(const QString &id, Level level, const QString &title, const QString &detail,
                 const QList<int> &frames = {})
    {
        Finding finding;
        finding.id = id;
        finding.level = level;
        finding.title = title;
        finding.detail = detail;
        finding.frames = frames;
        m_result.findings.append(finding);
        return m_result.findings.last();
    }

    bool palig() const { return m_model == VlmModel::PaliGemma; }
    QString modelName() const { return VlmModels::name(m_model); }
    bool trains(int frame) const { return m_part.value(frame, DatasetPart::Train) == DatasetPart::Train; }

    // ---- what would be written -----------------------------------------------------

    void samples()
    {
        static const QRegularExpression maskCodes(QStringLiteral("(<seg\\d{3}>){16}"));
        bool isLimit = false;
        const int longest = VlmModels::longestText(m_model, m_size, &isLimit);
        QMap<QString, Samples> byTask;
        QSet<int> tooLong;
        QSet<int> crowded;
        int tooLongSamples = 0;
        int longestSeen = 0;
        for (int i = 0; i < m_data.frames.size(); ++i) {
            const int key = m_data.frames.at(i);
            const int frame = m_data.frameOf(key);
            const DatasetPart part = m_part.value(key);
            for (const Vlm::Record &record : *m_data.records.constFind(key)) {
                const QString task = Vlm::taskName(record);
                Samples &kind = byTask[task];
                kind.task = task;
                ++(part == DatasetPart::Train ? kind.train : part == DatasetPart::Val ? kind.val : kind.test);
                if (record.objects.size() > kCrowded)
                    crowded.insert(frame);
                if (longest == 0 && kind.examples.size() >= 3)
                    continue;

                const bool masks = palig() && (record.task == Vlm::Task::Segment || record.task == Vlm::Task::ReferSegment);
                const QVector<QVector<int>> codes(masks ? record.objects.size() : 0, QVector<int>(16, 0));
                const std::optional<VlmModels::Sample> sample = VlmModels::write(m_model, record, codes);
                if (!sample)
                    continue;
                const QString &prompt = sample->prompt;
                QString answer = sample->answer;
                if (longest > 0) {
                    // Florence-2 reads the prompt and writes the answer apart.
                    const int tokens = VlmModels::tokensOf(answer) + (isLimit ? 0 : VlmModels::tokensOf(prompt)) + 2;
                    longestSeen = std::max(longestSeen, tokens);
                    if (tokens > longest) {
                        tooLong.insert(frame);
                        ++tooLongSamples;
                    }
                }
                answer.replace(maskCodes, QStringLiteral("<seg…>"));
                // From different images, and one that shows something if there is one.
                if (kind.examples.size() < 3
                    && (kind.examples.isEmpty() || kind.examples.last().frame != frame)) {
                    kind.examples.append({frame, prompt, answer});
                }
            }
        }
        for (const Vlm::Talk &talk : std::as_const(m_data.talks)) {
            Samples &kind = byTask[talk.task];
            kind.task = talk.task;
            ++(talk.part == DatasetPart::Train ? kind.train : talk.part == DatasetPart::Val ? kind.val : kind.test);
            if (kind.examples.size() < 3)
                kind.examples.append({talk.frames.first(), talk.turns.first().first, talk.turns.first().second});
        }
        m_result.samples = byTask.values().toVector();

        const int outlines = byTask.value(QStringLiteral("segment")).total()
                             + byTask.value(QStringLiteral("refer_segment")).total();
        if (palig() && outlines > 0 && !m_options.exporting.vlm.maskTokenizer) {
            add(QStringLiteral("no_mask_encoder"), Level::Problem,
                counted(outlines, "1 outline sample cannot be written", "%1 outline samples cannot be written"),
                QStringLiteral("PaliGemma's \"segment\" answers need its mask encoder. Set it up in AI › Model Manager "
                               "(\"PaliGemma mask encoder\"); without it they are left out."));
        }

        const QString shorter = QStringLiteral("Asking for one class per prompt makes the answers shorter: turn off "
                                               "\"Detect all classes in one prompt\".");
        if (tooLongSamples > 0 && isLimit) {
            add(QStringLiteral("long_answers"), Level::Problem,
                counted(tooLongSamples, "1 answer is longer than %2 can write", "%1 answers are longer than %2 can write")
                    .replace(QLatin1String("%2"), modelName()),
                QStringLiteral("It has room for %1 tokens; the longest answer here has about %2. A box takes 4 and an "
                               "outline 2 for each of its points. The training script leaves such samples out. %3")
                    .arg(longest).arg(longestSeen).arg(shorter),
                sorted(tooLong));
        } else if (tooLongSamples > 0) {
            const bool larger = m_size <= 224 && longestSeen <= 512;
            add(QStringLiteral("long_answers"), Level::Advice,
                counted(tooLongSamples, "1 sample is longer than PaliGemma is used to at this size", "%1 samples are longer than PaliGemma is used to at this size"),
                QStringLiteral("At %4 px it was trained with texts of up to %1 tokens; the longest here "
                               "has about %2. A box takes about 7 tokens and a mask about 23. The model may "
                               "stop before the end of such lists, and training on them needs more memory. %3")
                    .arg(longest).arg(longestSeen)
                    .arg(larger ? QStringLiteral("At 448 px all of them would fit.") : shorter)
                    .arg(m_size),
                sorted(tooLong));
        }
        if (m_model == VlmModel::Qwen && !crowded.isEmpty()) {
            add(QStringLiteral("crowded_answers"), Level::Advice,
                counted(crowded.size(), "1 image has more than %2 objects in one answer",
                        "%1 images have more than %2 objects in one answer")
                    .replace(QLatin1String("%2"), QString::number(kCrowded)),
                QStringLiteral("Qwen's makers say that it may write without end when there are more than 40 to 50 objects "
                               "of a kind. %1").arg(shorter), sorted(crowded));
        }
    }

    // What this model has no answer for, though it was asked for.
    void leftOut()
    {
        const Vlm::LeftOut &out = m_data.leftOut;
        if (out.noOutlines > 0) {
            add(QStringLiteral("no_outlines"), Level::Note,
                counted(out.noOutlines, "1 outline sample is left out", "%1 outline samples are left out"),
                QStringLiteral("%1 has no way of its own to write an outline. The polygons are still used as boxes. "
                               "PaliGemma, Gemma 4 and Florence-2 can learn outlines.").arg(modelName()));
        }
        if (out.noKeypoints > 0) {
            add(QStringLiteral("no_keypoints"), Level::Note,
                counted(out.noKeypoints, "1 keypoint sample is left out", "%1 keypoint samples are left out"),
                QStringLiteral("%1 has no way of its own to write keypoints. Qwen has one.").arg(modelName()));
        }
        const QStringList &asked = m_options.exporting.vlm.records.fromBoxes.languages;
        const bool unknown = std::any_of(asked.begin(), asked.end(),
                                         [this](const QString &language) { return !VlmModels::knows(m_model, language); });
        if (out.otherLanguages > 0 || (unknown && m_options.exporting.vlm.records.fromBoxes.any())) {
            add(QStringLiteral("other_languages"), Level::Advice,
                out.otherLanguages > 0 ? counted(out.otherLanguages, "1 sample in another language is left out",
                                                 "%1 samples in other languages are left out")
                                       : QStringLiteral("There are no questions in other languages than English"),
                QStringLiteral("%1 was made for English only. For Hindi, choose Qwen, Gemma 4 or PaliGemma.")
                    .arg(modelName()));
        }
    }

    // ---- work that is not finished ---------------------------------------------------

    void unfinished()
    {
        QList<int> open;
        QSet<int> drafts;
        for (auto it = m_data.content.constBegin(); it != m_data.content.constEnd(); ++it) {
            if (!it->shapes.isEmpty() && !it->boxesComplete)
                open.append(it.key());
            for (const ImageText &text : it->texts) {
                if (!text.isEmpty() && text.origin.isDraft())
                    drafts.insert(it.key());
            }
            for (const AnnoShape &shape : it->shapes) {
                if (!shape.text().isEmpty() && shape.text().origin.isDraft())
                    drafts.insert(it.key());
            }
        }
        if (!open.isEmpty()) {
            add(QStringLiteral("boxes_not_complete"), Level::Advice,
                counted(open.size(), "1 image has boxes, but is not marked complete", "%1 images have boxes, but are not marked complete"),
                QStringLiteral("Nothing that needs every object is written for them: no lists of objects, no "
                               "counting, no \"nothing here\". When an image has all its boxes, mark it with "
                               "Annotate › Boxes Complete."), open);
        }
        if (!drafts.isEmpty()) {
            const bool used = m_options.exporting.vlm.records.unreviewedText;
            add(QStringLiteral("drafts"), used ? Level::Problem : Level::Note,
                counted(drafts.size(), "1 image has text a model wrote and nobody has checked", "%1 images have text a model wrote and nobody has checked"),
                used ? QStringLiteral("The export is set to include it, so its mistakes would be learnt. Read it "
                                      "in the Text panel and press Accept.")
                     : QStringLiteral("It is left out until you press Accept in the Text panel."),
                sorted(drafts));
        }
        // With "one in 10", the nine between are labelled as well as any other.
        QSet<int> passedOver;
        if (m_options.exporting.everyNth > 1) {
            ExportOptions all = m_options.exporting;
            all.everyNth = 1;
            const QList<int> could = FrameExporter::framesToExport(m_project, all);
            const QList<int> chosen = FrameExporter::framesToExport(m_project, m_options.exporting);
            passedOver = QSet<int>(could.begin(), could.end()) - QSet<int>(chosen.begin(), chosen.end());
        }
        // What the review keeps out is labelled too.
        QList<int> toFix, unchecked;
        {
            ExportOptions all = m_options.exporting;
            all.leaveOutNeedsFix = all.onlyChecked = false;
            for (int frame : FrameExporter::framesToExport(m_project, all)) {
                const ReviewStatus status = m_project.annotationsAt(frame).status();
                if (status == ReviewStatus::NeedsFix)
                    toFix.append(frame);
                else if (status != ReviewStatus::Checked && m_options.exporting.onlyChecked)
                    unchecked.append(frame);
            }
        }
        if (!toFix.isEmpty()) {
            add(QStringLiteral("needs_fixing"), Level::Problem,
                counted(toFix.size(), "1 image needs fixing", "%1 images need fixing"),
                m_options.exporting.leaveOutNeedsFix
                    ? QStringLiteral("The review found something wrong on it, so it is left out. The note above the image says what.")
                    : QStringLiteral("The review found something wrong on it, and it is exported as it is."), toFix);
        }
        if (!unchecked.isEmpty()) {
            add(QStringLiteral("not_checked"), Level::Note,
                counted(unchecked.size(), "1 image is left out because nobody has checked it",
                        "%1 images are left out because nobody has checked them"),
                QStringLiteral("You chose to export only what was checked. Annotate \u203a Review goes through the others."), unchecked);
        }
        const QSet<int> keptBack = QSet<int>(toFix.begin(), toFix.end()) + QSet<int>(unchecked.begin(), unchecked.end());
        QList<int> untouched;
        for (int frame = 0; frame < m_project.frameCount(); ++frame) {
            if (!m_data.content.contains(frame) && !passedOver.contains(frame) && !keptBack.contains(frame))
                untouched.append(frame);
        }
        if (!passedOver.isEmpty()) {
            add(QStringLiteral("passed_over"), Level::Note,
                counted(passedOver.size(), "1 labelled image is passed over", "%1 labelled images are passed over"),
                QStringLiteral("The export takes one image in %1. That suits the frames of a video, where neighbours "
                               "are nearly the same. For single photos choose all of them, under Frames to use.")
                    .arg(m_options.exporting.everyNth));
        }
        if (!untouched.isEmpty()) {
            add(QStringLiteral("untouched_images"), Level::Note,
                counted(untouched.size(), "1 image has no boxes and no text, and is not used",
                        "%1 images have no boxes and no text, and are not used"),
                QStringLiteral("Nobody has said whether there is nothing on them or whether they are still to be "
                               "labelled. Mark the empty ones with Annotate › Boxes Complete: they teach the model "
                               "to say that there is nothing."), untouched);
        }
        if (!m_data.withoutSize.isEmpty()) {
            add(QStringLiteral("unreadable"), Level::Problem,
                counted(m_data.withoutSize.size(), "1 image cannot be read", "%1 images cannot be read"),
                QStringLiteral("The files are missing or damaged, so they are left out."), m_data.withoutSize);
        }
    }

    // ---- training and held-out parts ----------------------------------------------------

    void parts()
    {
        int train = 0;
        int held = 0;
        for (const DatasetPart part : std::as_const(m_part))
            ++(part == DatasetPart::Train ? train : held);
        if (train > 0 && train < kFewImages) {
            add(QStringLiteral("few_images"), Level::Advice,
                counted(train, "Only 1 image to train on", "Only %1 images to train on"),
                QStringLiteral("In Google's experiments PaliGemma came within 20% of its best score with 256 "
                               "examples of one task and within 10% with about 4,000. More images that differ "
                               "from each other help more than more samples from the same ones."));
        }
        if (train > 0 && held == 0) {
            add(QStringLiteral("nothing_held_out"), Level::Problem,
                QStringLiteral("No images are held out for validation"),
                QStringLiteral("Without them nothing shows whether the model learnt the task or only these "
                               "images. A tenth is usual."));
        } else if (held > 0 && held < kFewHeldOut) {
            add(QStringLiteral("few_held_out"), Level::Advice,
                counted(held, "Only 1 image is held out", "Only %1 images are held out"),
                QStringLiteral("One image more or less right changes the score a lot. %1 or more give a "
                               "steadier one.").arg(kFewHeldOut));
        }
        for (const QString &note : std::as_const(m_data.plan.notes))
            add(QStringLiteral("split"), Level::Note, QStringLiteral("How the images are divided"), note);
    }

    // ---- classes ---------------------------------------------------------------------------

    void classes()
    {
        const LabelSchema &schema = m_project.labelSchema();
        QMap<QString, int> training;
        QMap<QString, int> heldOut;
        QMap<QString, QSet<int>> framesOf;
        for (auto it = m_data.content.constBegin(); it != m_data.content.constEnd(); ++it) {
            for (const AnnoShape &shape : it->shapes) {
                const LabelClass *label = schema.findClass(shape.labelId());
                if (!label || !m_part.contains(it.key()))
                    continue;
                ++(trains(it.key()) ? training : heldOut)[label->trainingName()];
                framesOf[label->trainingName()].insert(it.key());
            }
        }

        QStringList unused;
        QStringList codes;
        QSet<QString> seen;
        static const QRegularExpression looksLikeCode(QStringLiteral("[_\\d]|[a-z][A-Z]"));
        for (const LabelClass &label : schema.classes()) {
            const QString name = label.trainingName();
            if (seen.contains(name))
                continue;
            seen.insert(name);
            if (!m_data.labelsInUse.contains(label.id) && !training.contains(name) && !heldOut.contains(name))
                unused.append(name);
            else if (looksLikeCode.match(name).hasMatch())
                codes.append(name);
        }
        QStringList untaught;
        QStringList rare;
        QSet<int> untaughtFrames;
        for (auto it = heldOut.constBegin(); it != heldOut.constEnd(); ++it) {
            if (!training.contains(it.key())) {
                untaught.append(it.key());
                untaughtFrames += framesOf.value(it.key());
            }
        }
        QSet<int> rareFrames;
        for (auto it = training.constBegin(); it != training.constEnd(); ++it) {
            if (it.value() < kFewObjects) {
                rare.append(QStringLiteral("%1 (%2)").arg(it.key()).arg(it.value()));
                rareFrames += framesOf.value(it.key());
            }
        }

        if (!untaught.isEmpty()) {
            add(QStringLiteral("class_not_in_training"), Level::Problem,
                counted(untaught.size(), "1 class is only on held-out images", "%1 classes are only on held-out images"),
                QStringLiteral("The model never sees them in training, and the score counts them: %1. Divide the "
                               "images afresh, or add training images with them.").arg(someOf(untaught)),
                sorted(untaughtFrames));
        }
        if (!rare.isEmpty()) {
            add(QStringLiteral("rare_classes"), Level::Advice,
                counted(rare.size(), "1 class has fewer than %2 objects to learn from", "%1 classes have fewer than %2 objects to learn from")
                    .replace(QLatin1String("%2"), QString::number(kFewObjects)),
                QStringLiteral("%1. Add images that show them, or give similar classes the same name for training, "
                               "which makes them one class.").arg(someOf(rare)),
                sorted(rareFrames));
        }
        if (!codes.isEmpty()) {
            add(QStringLiteral("code_names"), Level::Advice,
                counted(codes.size(), "1 class name does not read like words", "%1 class names do not read like words"),
                QStringLiteral("%1. The model already knows words such as \"traffic light\"; a code has to be learnt "
                               "from nothing. Give them names in Annotate › Names and Questions for Training. Your "
                               "own class names stay as they are.").arg(someOf(codes)));
        }
        if (!unused.isEmpty()) {
            add(QStringLiteral("unused_classes"), Level::Note,
                counted(unused.size(), "1 class has no objects", "%1 classes have no objects"),
                QStringLiteral("They are not asked about: %1.").arg(someOf(unused)));
        }
        if (!m_data.fromBoxes.alwaysPresent.isEmpty()) {
            add(QStringLiteral("always_present"), Level::Note,
                counted(m_data.fromBoxes.alwaysPresent.size(), "1 class is on every complete image", "%1 classes are on every complete image"),
                QStringLiteral("\"Is there one?\" would always be answered with yes, so it is not asked about: %1. "
                               "Images without them would make it a real question.")
                    .arg(someOf(m_data.fromBoxes.alwaysPresent)));
        }
        for (auto it = m_data.fromBoxes.unnamed.constBegin(); it != m_data.fromBoxes.unnamed.constEnd(); ++it) {
            add(QStringLiteral("no_name_") + it.key(), Level::Advice,
                counted(it->size(), "1 class has no name in ", "%1 classes have no name in ") + languageDisplayName(it.key()),
                QStringLiteral("There are no questions in this language about them: %1. Type their names in "
                               "Annotate › Names and Questions for Training.").arg(someOf(*it)));
        }
    }

    // ---- boxes -------------------------------------------------------------------------------

    void boxes()
    {
        const QVector<int> settings = VlmModels::imageSizes(m_model);
        const int chosen = m_size;
        QMap<int, int> smallAt;
        using Shapes = QMap<int, QVector<int>>;   // by frame
        Shapes smallOnes;
        Shapes twice;
        Shapes tiny;
        Shapes outside;
        const auto count = [](const Shapes &shapes) {
            int n = 0;
            for (const QVector<int> &here : shapes)
                n += int(here.size());
            return n;
        };
        int all = 0;
        for (auto it = m_data.content.constBegin(); it != m_data.content.constEnd(); ++it) {
            const QSize size = it->imageSize;
            if (size.isEmpty() || !m_part.contains(it.key()))
                continue;
            QVector<QPair<int, Vlm::Box>> here;
            for (int index = 0; index < it->shapes.size(); ++index) {
                const AnnoShape &shape = it->shapes.at(index);
                const bool crowd = shape.attributes().value(QLatin1String(ShapeAttribute::kCrowd)).toInt() == 1;
                const std::optional<Vlm::Box> box = Vlm::normalisedBox(shape, size);
                if (shape.type() == ShapeType::Keypoint || crowd)
                    continue;
                const QRectF rect = shape.boundingRect();
                const double beyond = std::max({-rect.left() / size.width(), -rect.top() / size.height(),
                                                rect.right() / size.width() - 1.0,
                                                rect.bottom() / size.height() - 1.0});
                if (!box || beyond > 0.02)
                    outside[it.key()].append(index);
                if (!box)
                    continue;
                if (rect.width() < 3.0 || rect.height() < 3.0)
                    tiny[it.key()].append(index);
                ++all;
                for (int setting : settings) {
                    const QSizeF tokens = VlmModels::tokensAcross(m_model, *box, size, setting);
                    if (std::min(tokens.width(), tokens.height()) < ImageParts::kLeastTokens
                        && !(setting == chosen && m_data.seenInParts.value(it.key()).contains(index))) {
                        ++smallAt[setting];
                        if (setting == chosen)
                            smallOnes[it.key()].append(index);
                    }
                }
                // Parts of one object overlap by right.
                if (!shape.attributes().value(QLatin1String(ShapeAttribute::kObjectGroup)).toString().isEmpty())
                    continue;
                for (const auto &other : std::as_const(here)) {
                    if (other.first == shape.labelId() && overlap(other.second, *box) > 0.9) {
                        twice[it.key()].append(index);
                        break;
                    }
                }
                here.append({shape.labelId(), *box});
            }
        }

        const int small = smallAt.value(chosen);
        if (all > 0 && small > 0) {
            const double share = double(small) / all;
            const auto named = [&](int setting) { return VlmModels::imageSizeText(m_model, setting); };
            QStringList larger;
            for (int setting : settings) {
                if (setting > chosen)
                    larger << QStringLiteral("%1 at %2").arg(percent(double(smallAt.value(setting)) / all), named(setting));
            }
            add(QStringLiteral("small_objects"), share > 0.1 ? Level::Problem : Level::Note,
                QStringLiteral("%1 of the objects are too small to see at %2").arg(percent(share), named(chosen)),
                QStringLiteral("The model gets the image in tokens of %1 × %1 pixels after fitting it to that size. %2 of %3 "
                               "objects are narrower than one and a half tokens there, so it has to guess them. %4")
                    .arg(QString::number(VlmModels::tokenPixels(m_model)), number(small), number(all),
                         (larger.isEmpty() ? QStringLiteral("This is the largest size of this model.")
                                           : QStringLiteral("It would be %1.").arg(larger.join(QStringLiteral(", "))))
                             + (m_options.exporting.vlm.parts > 1
                                    ? QStringLiteral(" The parts of the images are counted already.")
                                    : QStringLiteral(" Cutting the images into parts, a choice in the export window, "
                                                     "makes most of them large enough."))),
                smallOnes.keys()).shapes = smallOnes;
        }
        if (const int twiceCount = count(twice)) {
            add(QStringLiteral("double_boxes"), Level::Problem,
                counted(twiceCount, "1 object seems to be boxed twice", "%1 objects seem to be boxed twice"),
                QStringLiteral("Two boxes of one class cover almost the same place. The model would learn to repeat "
                               "itself, and counts are wrong. Delete one of the two."), twice.keys()).shapes = twice;
        }
        if (const int tinyCount = count(tiny)) {
            add(QStringLiteral("tiny_boxes"), Level::Advice,
                counted(tinyCount, "1 box is less than 3 pixels wide or high", "%1 boxes are less than 3 pixels wide or high"),
                QStringLiteral("Often a slip of the mouse, or what an object cut by the edge of the image left."),
                tiny.keys()).shapes = tiny;
        }
        if (const int outsideCount = count(outside)) {
            add(QStringLiteral("outside_boxes"), Level::Advice,
                counted(outsideCount, "1 box reaches outside its image", "%1 boxes reach outside their image"),
                QStringLiteral("They are cut off at the edge. If many are, the labels may belong to images of "
                               "another size."), outside.keys()).shapes = outside;
        }
    }

    // ---- text -----------------------------------------------------------------------------------

    void texts()
    {
        const Vlm::Options &wanted = m_options.exporting.vlm.records;
        QMap<QString, QSet<int>> captioned;       // by language
        QHash<QString, QSet<int>> sameCaption;
        QSet<int> anyCaption;
        QSet<int> misnamed;
        QStringList misnamedWords;
        QSet<int> forbidden;
        const LabelSchema &schema = m_project.labelSchema();

        QVector<QPair<QString, QRegularExpression>> words;    // class and how a caption names it
        for (const LabelClass &label : schema.classes()) {
            if (!m_data.classes.boxed.contains(label.trainingName()))
                continue;
            QStringList ways{label.trainingName(), label.trainingPlural()};
            ways += label.words.synonyms;
            for (QString &way : ways)
                way = QRegularExpression::escape(way);
            words.append({label.trainingName(),
                          QRegularExpression(QStringLiteral("(?<!\\bno )(?<!\\bwithout )(?<!\\bwithout a )\\b(?:%1)\\b")
                                                 .arg(ways.join(QLatin1Char('|'))),
                                             QRegularExpression::CaseInsensitiveOption)});
        }

        for (auto it = m_data.content.constBegin(); it != m_data.content.constEnd(); ++it) {
            QSet<QString> here;
            for (const AnnoShape &shape : it->shapes) {
                if (const LabelClass *label = schema.findClass(shape.labelId()))
                    here.insert(label->trainingName());
                if (m_model != VlmModel::Qwen && shape.text().kind == ShapeText::Kind::Words
                    && VlmModels::cleanName(m_model, shape.text().text) != shape.text().text.simplified()) {
                    forbidden.insert(it.key());
                }
            }
            for (const ImageText &text : it->texts) {
                if (text.kind != ImageText::Kind::Caption || text.isEmpty())
                    continue;
                const QString language = text.language.isEmpty() ? QStringLiteral("en") : text.language;
                captioned[language].insert(it.key());
                anyCaption.insert(it.key());
                sameCaption[text.text.simplified().toLower()].insert(it.key());
                if (language != QLatin1String("en") || !it->boxesComplete)
                    continue;
                for (const auto &[name, pattern] : std::as_const(words)) {
                    if (!here.contains(name) && pattern.match(text.text).hasMatch()) {
                        misnamed.insert(it.key());
                        if (!misnamedWords.contains(name))
                            misnamedWords.append(name);
                    }
                }
            }
        }

        if (wanted.captions && !anyCaption.isEmpty()) {
            QList<int> without;
            for (auto it = m_data.content.constBegin(); it != m_data.content.constEnd(); ++it) {
                if (!anyCaption.contains(it.key()))
                    without.append(it.key());
            }
            if (!without.isEmpty()) {
                add(QStringLiteral("no_caption"), Level::Note,
                    counted(without.size(), "1 image has no caption", "%1 images have no caption"),
                    QStringLiteral("They give other samples, but none for describing an image."), without);
            }
            for (auto language = captioned.constBegin(); captioned.size() > 1 && language != captioned.constEnd();
                 ++language) {
                const QSet<int> missing = anyCaption - language.value();
                if (!missing.isEmpty()) {
                    add(QStringLiteral("no_caption_") + language.key(), Level::Advice,
                        counted(missing.size(), "1 image has a caption, but none in ", "%1 images have a caption, but none in ")
                            + languageDisplayName(language.key()),
                        QStringLiteral("A model learns each language about as well as it is shown."), sorted(missing));
                }
            }
            QSet<int> repeated;
            int captions = 0;
            for (const QSet<int> &frames : std::as_const(sameCaption)) {
                if (frames.size() >= 3) {
                    repeated += frames;
                    ++captions;
                }
            }
            if (captions > 0) {
                add(QStringLiteral("same_caption"), Level::Advice,
                    counted(captions, "1 caption is used on several images", "%1 captions are used on several images"),
                    QStringLiteral("The same sentence for different images teaches the model to say it without "
                                   "looking. Say what is particular to each image."), sorted(repeated));
            }
        }
        if (!misnamed.isEmpty()) {
            add(QStringLiteral("caption_without_box"), Level::Advice,
                counted(misnamed.size(), "The caption of 1 image names something that has no box", "The captions of %1 images name something that has no box"),
                QStringLiteral("These images are marked complete, so either the caption names what is not there, or a "
                               "box is missing: %1.").arg(someOf(misnamedWords)), sorted(misnamed));
        }
        if (!m_data.leftOut.phrasesLikeClasses.isEmpty()) {
            add(QStringLiteral("phrase_like_class"), Level::Advice,
                counted(m_data.leftOut.phrasesLikeClasses.size(), "1 phrase is the same as a class name", "%1 phrases are the same as a class name"),
                QStringLiteral("\"%1\" already asks for every object of the class, so these are left out as phrases for one "
                               "of them. Say what sets the object apart.")
                    .arg(m_data.leftOut.phrasesLikeClasses.join(QStringLiteral("\", \""))));
        }
        if (!forbidden.isEmpty()) {
            add(QStringLiteral("forbidden_characters"), Level::Advice,
                counted(forbidden.size(), "1 image has words with characters %2 cannot write",
                        "%1 images have words with characters %2 cannot write").replace(QLatin1String("%2"), modelName()),
                QStringLiteral("Its answers give %1 a meaning of their own, so the \"read text\" samples of these images "
                               "are left out.").arg(palig() ? QStringLiteral("; < and >") : QStringLiteral("< and >")),
                sorted(forbidden));
        }
    }

    // ---- questions somebody wrote -------------------------------------------------------------------

    void answers()
    {
        static const QSet<QString> yes{"yes", "हाँ", "हां"};
        static const QSet<QString> no{"no", "नहीं"};
        int yesCount = 0;
        int noCount = 0;
        QSet<int> conflicts;
        struct Asked
        {
            QString question;
            QHash<QString, int> answers;
            QSet<int> frames;
            int times = 0;
        };
        QHash<QString, Asked> byQuestion;
        for (int frame : std::as_const(m_data.frames)) {
            QHash<QString, QString> here;
            for (const Vlm::Record &record : *m_data.records.constFind(frame)) {
                if (record.task != Vlm::Task::Question || !record.madeAbout.isEmpty())
                    continue;
                const QString question = record.language + QLatin1Char(' ') + record.question.toLower();
                QString answer = record.text.simplified().toLower();
                if (answer.endsWith(QLatin1Char('.')))
                    answer.chop(1);
                yesCount += yes.contains(answer) ? 1 : 0;
                noCount += no.contains(answer) ? 1 : 0;
                if (here.contains(question) && here.value(question) != answer)
                    conflicts.insert(frame);
                here.insert(question, answer);
                Asked &asked = byQuestion[question];
                asked.question = record.question;
                ++asked.answers[answer];
                ++asked.times;
                asked.frames.insert(frame);
            }
        }
        if (!conflicts.isEmpty()) {
            add(QStringLiteral("two_answers"), Level::Problem,
                counted(conflicts.size(), "1 image answers the same question in two ways", "%1 images answer the same question in two ways"),
                QStringLiteral("The model cannot learn both. Keep the better answer, or put them into one."),
                sorted(conflicts));
        }
        const int decided = yesCount + noCount;
        if (decided >= 20 && (yesCount < 0.35 * decided || yesCount > 0.65 * decided)) {
            add(QStringLiteral("yes_no_balance"), Level::Advice,
                QStringLiteral("Your yes-or-no questions are answered with yes %1 of the time")
                    .arg(percent(double(yesCount) / decided)),
                QStringLiteral("%1 yes and %2 no. A model that always gives the commoner answer would already look good. "
                               "About as many of each works best; the questions made from boxes are balanced already.")
                    .arg(number(yesCount), number(noCount)));
        }
        QStringList oneAnswer;
        QSet<int> oneAnswerFrames;
        for (const Asked &asked : std::as_const(byQuestion)) {
            int most = 0;
            QString answer;
            for (auto it = asked.answers.constBegin(); it != asked.answers.constEnd(); ++it) {
                if (it.value() > most || (it.value() == most && it.key() < answer)) {
                    most = it.value();
                    answer = it.key();
                }
            }
            if (asked.times >= 20 && most > 0.8 * asked.times) {
                oneAnswer.append(QStringLiteral("\"%1\" is answered with \"%2\" %3 of %4 times")
                                     .arg(asked.question, answer).arg(most).arg(asked.times));
                oneAnswerFrames += asked.frames;
            }
        }
        if (!oneAnswer.isEmpty()) {
            oneAnswer.sort();
            add(QStringLiteral("one_answer"), Level::Advice,
                counted(oneAnswer.size(), "1 question nearly always has the same answer", "%1 questions nearly always have the same answer"),
                QStringLiteral("The model would learn the answer and not to look: %1.").arg(someOf(oneAnswer)),
                sorted(oneAnswerFrames));
        }
    }

    // ---- images that look the same -------------------------------------------------------------------

    bool images()
    {
        QList<int> frames = m_data.frames;
        frames.removeIf([this](int key) { return m_data.parts.contains(key); });
        std::vector<ImageLikeness> likes(frames.size());
        QStringList paths;
        for (int frame : frames)
            paths.append(m_project.framePath(frame));
        const bool finished = parallelFor(int(frames.size()), [&](int i) {
            if (!paths.at(i).isEmpty())
                likes[i] = ImageLikeness::ofFile(paths.at(i));
        }, m_options.exporting.progress);
        if (!finished)
            return false;

        QVector<int> training;
        QVector<int> held;
        for (int i = 0; i < frames.size(); ++i)
            (trains(frames.at(i)) ? training : held).append(i);

        // For every held-out image the first training image like it. A pair is
        // enough to know that its score means little.
        std::vector<int> twin(held.size(), -1);
        const bool compared = parallelFor(int(held.size()), [&](int h) {
            for (int t : std::as_const(training)) {
                if (ImageLikeness::nearlySame(likes[t], likes[held.at(h)])) {
                    twin[h] = t;
                    return;
                }
            }
        }, [this, &frames](int, int) {
            const ExportOptions &e = m_options.exporting;
            return !e.progress || e.progress(int(frames.size()), int(frames.size()));
        });
        if (!compared)
            return false;
        QVector<QPair<int, int>> pairs;
        QList<int> heldFrames;
        for (int h = 0; h < held.size(); ++h) {
            if (twin[h] >= 0) {
                pairs.append({frames.at(twin[h]), frames.at(held.at(h))});
                heldFrames.append(frames.at(held.at(h)));
            }
        }
        if (!pairs.isEmpty()) {
            add(QStringLiteral("shared_images"), Level::Problem,
                counted(pairs.size(), "1 held-out image looks almost like a training image",
                        "%1 held-out images look almost like a training image"),
                QStringLiteral("Of %1 held-out images. The model has as good as seen them, so its score comes out "
                               "too high. Move them into training, and hold out images from another place or time.")
                    .arg(number(held.size())), heldFrames).pairs = pairs;
        }

        // The same image again within the training part.
        QHash<quint64, QVector<int>> byGradient;
        QVector<QPair<int, int>> repeats;
        QList<int> repeated;
        for (int i : std::as_const(training)) {
            const ImageLikeness &like = likes[i];
            if (!like.valid)
                continue;
            QVector<int> &alike = byGradient[like.flat ? 0 : like.gradient];
            const auto same = std::find_if(alike.constBegin(), alike.constEnd(), [&](int k) {
                return likes[k].mean == like.mean && likes[k].tones == like.tones;
            });
            if (same != alike.constEnd()) {
                repeats.append({frames.at(*same), frames.at(i)});
                repeated.append(frames.at(i));
            } else {
                alike.append(i);
            }
        }
        if (!repeats.isEmpty()) {
            add(QStringLiteral("repeated_images"), Level::Advice,
                counted(repeats.size(), "1 training image is there twice", "%1 training images are there twice"),
                QStringLiteral("A copy teaches nothing new and gives its image more weight. If the two are labelled "
                               "differently, one of them is wrong."), repeated).pairs = repeats;
        }
        return true;
    }

    const Project &m_project;
    Options m_options;
    const VlmModel m_model;
    const int m_size;
    VlmDataset m_data;
    QHash<int, DatasetPart> m_part;
    Result m_result;
};

} // namespace

const Finding *Result::find(const QString &id) const
{
    for (const Finding &finding : findings) {
        if (finding.id == id)
            return &finding;
    }
    return nullptr;
}

Result run(const Project &project, const Options &options)
{
    return Checker(project, options).run();
}

DatasetSplit withPairsInTraining(DatasetSplit split, const QVector<QPair<int, int>> &pairs)
{
    for (const auto &pair : pairs)
        split.frames.insert(pair.second, DatasetPart::Train);
    return split;
}

} // namespace DatasetCheck
