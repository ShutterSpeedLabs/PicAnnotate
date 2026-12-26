#include "vlmcheck.h"

#include "draftprompts.h"

#include "../core/project.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>

namespace VlmCheck {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("VlmCheck", text);
}

const AnnoShape *shapeByRef(const QVector<AnnoShape> &shapes, const QString &ref)
{
    for (const AnnoShape &shape : shapes) {
        if (shape.ref() == ref)
            return &shape;
    }
    return nullptr;
}

QString classNames(const Project &project)
{
    QStringList names;
    for (const LabelClass &label : project.labelSchema().classes())
        names << label.trainingName();
    names.removeAll(QString());
    names.removeDuplicates();
    return names.join(QStringLiteral(", "));
}

// The class that a model means with a word, or nothing: "a truck", "Trucks".
const LabelClass *classMeant(const Project &project, const QString &said)
{
    QString name = said.simplified();
    for (const char *article : {"a ", "an ", "the "}) {
        if (name.startsWith(QLatin1String(article), Qt::CaseInsensitive))
            name = name.mid(int(qstrlen(article)));
    }
    if (const LabelClass *label = project.labelSchema().findClassByAnyName(name))
        return label;
    for (const LabelClass &label : project.labelSchema().classes()) {
        if (label.trainingName().compare(name, Qt::CaseInsensitive) == 0 || label.trainingPlural().compare(name, Qt::CaseInsensitive) == 0)
            return &label;
    }
    return nullptr;
}

// The object cut out with what is around it, enlarged when it is small, its box drawn on it.
QImage objectView(const QImage &image, const AnnoShape &shape)
{
    const QRectF box = shape.boundingRect();
    const double margin = std::max(12.0, 0.6 * std::max(box.width(), box.height()));
    const QRect part = box.adjusted(-margin, -margin, margin, margin).toAlignedRect().intersected(image.rect());
    QImage view = image.copy(part).convertToFormat(QImage::Format_RGB32);
    if (view.isNull())
        return view;
    double scale = 1.0;
    const int side = std::max(view.width(), view.height());
    if (side < 512) {
        scale = 512.0 / side;
        view = view.scaled(view.size() * scale, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    QPainter painter(&view);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(scale, scale);
    painter.translate(-part.topLeft());
    // Black beside red: one of the two can be seen on every image, thermal ones too.
    for (const auto &[color, width] : {std::pair(QColor(Qt::black), 4.0), std::pair(QColor(0xff, 0x30, 0x30), 2.0)}) {
        painter.setPen(QPen(color, width / scale));
        if (shape.type() == ShapeType::Polygon)
            painter.drawPolygon(QPolygonF(shape.points()));
        else if (shape.type() == ShapeType::Rect)
            painter.drawPolygon(QPolygonF(shape.rotatedRectCorners()));
        else
            painter.drawRect(box);
    }
    return view;
}

QJsonObject word(const QStringList &options)
{
    return {{"type", "string"}, {"enum", QJsonArray::fromStringList(options)}};
}

QJsonObject text()
{
    return {{"type", "string"}};
}

} // namespace

QJsonObject OwnQuestion::toJson() const
{
    return {{"question", question}, {"yes_is_finding", yesIsFinding}, {"of_objects", ofObjects}, {"class", labelId}};
}

OwnQuestion OwnQuestion::fromJson(const QJsonObject &obj)
{
    return {obj["question"].toString().simplified(), obj["yes_is_finding"].toBool(true), obj["of_objects"].toBool(), obj["class"].toInt(-1)};
}

Options Options::saved()
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("ai/vlmCheck"));
    Options o;
    o.labels = settings.value(QStringLiteral("labels"), o.labels).toBool();
    o.missing = settings.value(QStringLiteral("missing"), o.missing).toBool();
    o.images = settings.value(QStringLiteral("images"), o.images).toBool();
    o.texts = settings.value(QStringLiteral("texts"), o.texts).toBool();
    o.about = settings.value(QStringLiteral("about")).toString();
    const QJsonArray own = QJsonDocument::fromJson(settings.value(QStringLiteral("own")).toByteArray()).array();
    for (const QJsonValue &one : own)
        o.own.append(OwnQuestion::fromJson(one.toObject()));
    return o;
}

void Options::save() const
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("ai/vlmCheck"));
    settings.setValue(QStringLiteral("labels"), labels);
    settings.setValue(QStringLiteral("missing"), missing);
    settings.setValue(QStringLiteral("images"), images);
    settings.setValue(QStringLiteral("texts"), texts);
    settings.setValue(QStringLiteral("about"), about);
    QJsonArray list;
    for (const OwnQuestion &one : own)
        list.append(one.toJson());
    settings.setValue(QStringLiteral("own"), QJsonDocument(list).toJson(QJsonDocument::Compact));
}

QJsonObject Opinion::toJson() const
{
    QJsonObject obj{{"verdict", int(verdict)}, {"why", why}};
    if (!seen.isEmpty())
        obj["seen"] = seen;
    if (loose)
        obj["loose"] = true;
    return obj;
}

Opinion Opinion::fromJson(const QJsonObject &obj)
{
    return {Verdict(std::clamp(obj["verdict"].toInt(2), 0, 2)), obj["why"].toString(), obj["seen"].toString(), obj["loose"].toBool()};
}

QVector<Target> targetsOn(const Project &project, int frame, const Options &options)
{
    QVector<Target> targets;
    const FrameAnnotations &stored = project.annotationsAt(frame);
    if (stored.isLeftOut())
        return targets;
    if (options.images)
        targets.append({Ask::Image, frame, {}, -1});
    QVector<AnnoShape> objects;
    for (const AnnoShape &shape : project.resolvedShapes(frame)) {
        const QRectF box = shape.boundingRect();
        const AnnoTrack *track = shape.trackId() >= 0 ? project.tracks().track(shape.trackId()) : nullptr;
        // One look at a track in a while is enough: its class is the same on every frame.
        const bool skipped = track && frame != track->firstFrame() && (frame - track->firstFrame()) % 50 != 0;
        if (shape.type() != ShapeType::Keypoint && std::min(box.width(), box.height()) >= std::max(2, options.leastSide) && !skipped)
            objects.append(shape);
    }
    if (options.labels) {
        for (const AnnoShape &shape : std::as_const(objects)) {
            if (project.labelSchema().findClass(shape.labelId()))
                targets.append({Ask::Label, frame, shape.ref(), -1});
        }
    }
    // Where nobody has said that all boxes are there, one that is missing is no mistake.
    if (options.missing && !project.labelSchema().classes().isEmpty() && (stored.boxesComplete() || stored.isDone()))
        targets.append({Ask::Missing, frame, {}, -1});
    if (options.texts) {
        for (int i = 0; i < stored.texts().size(); ++i) {
            if (!stored.texts().at(i).isEmpty() && stored.texts().at(i).kind != ImageText::Kind::Ocr)
                targets.append({Ask::Text, frame, {}, i});
        }
    }
    for (int q = 0; q < options.own.size(); ++q) {
        const OwnQuestion &own = options.own.at(q);
        if (own.question.isEmpty())
            continue;
        if (!own.ofObjects) {
            targets.append({Ask::Own, frame, {}, q});
            continue;
        }
        for (const AnnoShape &shape : std::as_const(objects)) {
            if (own.labelId < 0 || own.labelId == shape.labelId())
                targets.append({Ask::Own, frame, shape.ref(), q});
        }
    }
    return targets;
}

ChatServer::Request request(const Project &project, const QImage &image, const Target &target, const Options &options)
{
    ChatServer::Request request;
    request.system = QStringLiteral("You check the labels of a dataset for computer vision. Judge only by what can be seen in the "
                                    "image. When the image does not show it clearly, say unsure instead of guessing.");
    QStringList prompt;
    if (!options.about.trimmed().isEmpty())
        prompt << QStringLiteral("About these images: %1").arg(options.about.simplified());
    const QVector<AnnoShape> shapes = project.resolvedShapes(target.frame);
    const AnnoShape *shape = target.shape.isEmpty() ? nullptr : shapeByRef(shapes, target.shape);
    const LabelClass *label = shape ? project.labelSchema().findClass(shape->labelId()) : nullptr;
    const QJsonObject verdict = word({"right", "wrong", "unsure"});
    request.mostTokens = 200;
    switch (target.ask) {
    case Ask::Label:
        if (!shape || !label)
            return {};
        request.images = {objectView(image, *shape)};
        prompt << QStringLiteral("A red box was drawn around one object. Its label says: %1.").arg(label->trainingName());
        prompt << QStringLiteral("The dataset has these classes: %1.").arg(classNames(project));
        prompt << QStringLiteral("Answer with JSON only: \"class\" is \"right\" if the object in the box is really %1, \"wrong\" if it is "
                                 "something else, \"unsure\" if it cannot be told. \"seen\" is what the object is, one of the classes or "
                                 "\"nothing\" or \"other\". \"box\" is \"fits\" if the box is close around the whole object, else "
                                 "\"too_large\", \"too_small\" or \"beside\". \"why\" gives the reason in at most 12 words.")
                      .arg(label->withArticle(label->trainingName()));
        request.schema = DraftPrompts::objectSchema({{"class", verdict}, {"seen", text()},
                                                     {"box", word({"fits", "too_large", "too_small", "beside", "unsure"})}, {"why", text()}});
        break;
    case Ask::Missing: {
        QVector<QRectF> boxes;
        for (const AnnoShape &one : shapes)
            boxes << one.boundingRect();
        request.images = {boxes.isEmpty() ? image : DraftPrompts::withNumberedBoxes(image, boxes)};
        prompt << QStringLiteral("The objects of these classes should all be labelled: %1.").arg(classNames(project));
        prompt << (boxes.isEmpty() ? QStringLiteral("Nothing is labelled on this image.")
                                   : QStringLiteral("Every labelled object has a numbered box."));
        prompt << QStringLiteral("Answer with JSON only: \"complete\" is \"right\" if no object of these classes is without a box, \"wrong\" "
                                 "if one or more clearly have none, \"unsure\" if it cannot be told. \"missing\" lists the classes of the "
                                 "objects without a box, separated by commas. \"why\" says in at most 15 words where they are.");
        request.schema = DraftPrompts::objectSchema({{"complete", verdict}, {"missing", text()}, {"why", text()}});
        break;
    }
    case Ask::Image:
        request.images = {image};
        prompt << QStringLiteral("Is this image fit for training a model? Answer with JSON only: \"usable\" is \"wrong\" if the image is "
                                 "badly blurred, covered, broken, a screenshot, a drawing, a collage or has text laid over it%1; \"right\" if "
                                 "it is fine; \"unsure\" if it cannot be told. \"why\" gives the reason in at most 12 words.")
                      .arg(options.about.trimmed().isEmpty() ? QString() : QStringLiteral(", or does not fit what was said about these images"));
        request.schema = DraftPrompts::objectSchema({{"usable", verdict}, {"why", text()}});
        break;
    case Ask::Text: {
        const ImageText written = project.annotationsAt(target.frame).texts().value(target.index);
        request.images = {image};
        prompt << (written.kind == ImageText::Kind::Question
                       ? QStringLiteral("A question about this image: %1\nThe answer that was written: %2").arg(written.text, written.answer)
                       : QStringLiteral("A description of this image: %1").arg(written.text));
        prompt << QStringLiteral("Answer with JSON only: \"true\" is \"right\" if all of %1 is true for this image, \"wrong\" if any part of "
                                 "it is not, \"unsure\" if it cannot be told. \"why\" says in at most 20 words what is not true.")
                      .arg(written.kind == ImageText::Kind::Question ? QStringLiteral("the answer") : QStringLiteral("the description"));
        request.schema = DraftPrompts::objectSchema({{"true", verdict}, {"why", text()}});
        break;
    }
    case Ask::Own: {
        const OwnQuestion own = options.own.value(target.index);
        request.images = {shape ? objectView(image, *shape) : image};
        if (shape)
            prompt << QStringLiteral("The question is about the object in the red box%1.").arg(label ? QStringLiteral(", ") + label->withArticle(label->trainingName()) : QString());
        prompt << own.question;
        prompt << QStringLiteral("Answer with JSON only: \"answer\" is \"yes\", \"no\" or \"unsure\". \"why\" gives the reason in at most 12 words.");
        request.schema = DraftPrompts::objectSchema({{"answer", word({"yes", "no", "unsure"})}, {"why", text()}});
        break;
    }
    }
    request.prompt = prompt.join(QLatin1Char('\n'));
    return request;
}

std::optional<Opinion> read(const Project &project, const QString &answer, const Target &target, const Options &options)
{
    QJsonObject obj;
    if (!DraftPrompts::readObject(answer, &obj))
        return std::nullopt;
    const auto verdictIn = [&obj](const char *key) -> std::optional<Verdict> {
        const QString said = obj[QLatin1String(key)].toString().trimmed().toLower();
        if (said == QLatin1String("right"))
            return Verdict::Right;
        if (said == QLatin1String("wrong"))
            return Verdict::Wrong;
        if (said == QLatin1String("unsure"))
            return Verdict::Unsure;
        return std::nullopt;
    };
    Opinion opinion;
    opinion.why = obj["why"].toString().simplified().left(300);
    std::optional<Verdict> verdict;
    switch (target.ask) {
    case Ask::Label: {
        verdict = verdictIn("class");
        if (!verdict)
            return std::nullopt;
        const QVector<AnnoShape> shapes = project.resolvedShapes(target.frame);
        const AnnoShape *shape = shapeByRef(shapes, target.shape);
        const LabelClass *seen = classMeant(project, obj["seen"].toString());
        opinion.seen = seen ? seen->name : obj["seen"].toString().simplified();
        // Models contradict themselves: "wrong", and then name the class that it has.
        if (*verdict == Verdict::Wrong && seen && shape && seen->id == shape->labelId())
            verdict = Verdict::Unsure;
        const QString box = obj["box"].toString();
        if (*verdict == Verdict::Right && (box == QLatin1String("too_large") || box == QLatin1String("too_small") || box == QLatin1String("beside"))) {
            verdict = Verdict::Wrong;
            opinion.loose = true;
            opinion.seen = box;
        }
        break;
    }
    case Ask::Missing: {
        verdict = verdictIn("complete");
        QStringList classes;
        for (const QString &name : obj["missing"].toString().split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            if (const LabelClass *label = classMeant(project, name)) {
                if (!classes.contains(label->name))
                    classes << label->name;
            }
        }
        opinion.seen = classes.join(QStringLiteral(", "));
        // Something is missing, but nothing of a class that this dataset has.
        if (verdict == Verdict::Wrong && classes.isEmpty())
            verdict = Verdict::Unsure;
        break;
    }
    case Ask::Image:
        verdict = verdictIn("usable");
        break;
    case Ask::Text:
        verdict = verdictIn("true");
        break;
    case Ask::Own: {
        const QString said = obj["answer"].toString().trimmed().toLower();
        if (said == QLatin1String("unsure"))
            verdict = Verdict::Unsure;
        else if (said == QLatin1String("yes") || said == QLatin1String("no"))
            verdict = (said == QLatin1String("yes")) == options.own.value(target.index).yesIsFinding ? Verdict::Wrong : Verdict::Right;
        break;
    }
    }
    if (!verdict)
        return std::nullopt;
    opinion.verdict = *verdict;
    return opinion;
}

QVector<QualityCheck::Finding> findings(const Project &project, const QVector<Judged> &judged, const Options &options,
                                        const QString &firstName, const QString &secondName)
{
    using QualityCheck::Finding;
    using QualityCheck::Item;
    using QualityCheck::Level;
    QVector<Item> classes, boxes, missing, images, texts;
    QVector<QVector<Item>> own(options.own.size());
    for (const Judged &one : judged) {
        if (!one.first && !one.second)
            continue;
        const auto says = [](const std::optional<Opinion> &opinion, Verdict verdict) { return opinion && opinion->verdict == verdict; };
        // Who objects counts; the strong model more than the small one.
        double sure = 0.0;
        if (one.second)
            sure = says(one.second, Verdict::Wrong) ? (says(one.first, Verdict::Wrong) ? 1.0 : 0.85)
                   : says(one.second, Verdict::Unsure) && says(one.first, Verdict::Wrong) ? 0.5
                   : says(one.first, Verdict::Wrong) ? 0.25 : 0.0;
        else
            sure = says(one.first, Verdict::Wrong) ? 0.7 : 0.0;
        if (sure <= 0.0)
            continue;
        const Opinion &told = says(one.second, Verdict::Wrong) || !says(one.first, Verdict::Wrong) ? *one.second : *one.first;
        Item item;
        item.frame = one.target.frame;
        item.shape = one.target.shape;
        item.sure = sure;
        item.note = told.why;
        if (one.second) {
            item.note += sure >= 1.0 ? tr(" (both models)")
                         : sure == 0.85 ? tr(" (%1)").arg(secondName)
                                        : tr(" (%1; %2 does not agree)").arg(firstName, secondName);
        }
        switch (one.target.ask) {
        case Ask::Label:
            if (told.loose) {
                item.note = (told.seen == QLatin1String("too_large")   ? tr("box too large: ")
                             : told.seen == QLatin1String("too_small") ? tr("box too small: ")
                                                                       : tr("box beside it: ")) + item.note;
                boxes.append(item);
            } else {
                if (const LabelClass *label = project.labelSchema().findClassByName(told.seen))
                    item.label = label->id;
                item.note = (told.seen.isEmpty() ? QString() : tr("rather %1: ").arg(told.seen)) + item.note;
                classes.append(item);
            }
            break;
        case Ask::Missing:
            item.note = told.seen + QStringLiteral(": ") + item.note;
            missing.append(item);
            break;
        case Ask::Image:
            images.append(item);
            break;
        case Ask::Text: {
            const ImageText text = project.annotationsAt(one.target.frame).texts().value(one.target.index);
            item.note = QStringLiteral("\"%1\": %2").arg((text.kind == ImageText::Kind::Question ? text.answer : text.text).left(60), item.note);
            texts.append(item);
            break;
        }
        case Ask::Own:
            if (one.target.index < own.size())
                own[one.target.index].append(item);
            break;
        }
    }
    QVector<Finding> out;
    const QSet<QString> settled = project.notes().settled;
    const auto add = [&](const QString &id, const QString &title, const QString &detail, QVector<Item> items, bool aboutImages) {
        items.removeIf([&](const Item &item) { return settled.contains(QualityCheck::keyOf(project, id, item)); });
        std::stable_sort(items.begin(), items.end(), [](const Item &a, const Item &b) { return a.sure > b.sure; });
        if (!items.isEmpty())
            out.append({id, Level::Advice, title.arg(items.size()), detail, items, aboutImages});
    };
    const QString weigh = tr(" The likeliest come first. The model may be the one that is wrong: you decide.");
    add(QStringLiteral("ai_class"), tr("Perhaps another class: %1"), tr("The model sees something else in the box than the label says.") + weigh, classes, false);
    add(QStringLiteral("ai_missing"), tr("Objects perhaps without a label: %1 images"), tr("The model sees objects of your classes that have no box.") + weigh, missing, false);
    add(QStringLiteral("ai_box"), tr("Boxes that perhaps do not fit: %1"), tr("Models are not exact about edges; only the clear cases are worth a look.") + weigh, boxes, false);
    add(QStringLiteral("ai_image"), tr("Images that are perhaps not usable: %1"), tr("Blurred, covered, a drawing, or not what the dataset is about.") + weigh, images, true);
    add(QStringLiteral("ai_text"), tr("Texts that are perhaps not true: %1"), tr("A caption or an answer says something that the image does not show.") + weigh, texts, false);
    for (int q = 0; q < own.size(); ++q) {
        QString title = options.own.at(q).question;
        title.replace(QLatin1Char('%'), QStringLiteral("% "));
        add(QStringLiteral("ai_own_%1").arg(QString::fromLatin1(QCryptographicHash::hash(options.own.at(q).question.toUtf8(), QCryptographicHash::Md5).toHex().left(8))),
            title + QStringLiteral(" %1"), tr("Your own question. The model answered: %1.").arg(options.own.at(q).yesIsFinding ? tr("yes") : tr("no")) + weigh,
            own.at(q), !options.own.at(q).ofObjects);
    }
    return out;
}

} // namespace VlmCheck

// ---- the run ------------------------------------------------------------------------------

struct VlmCheckRun::Work
{
    quint64 run = 0;
    int judged = -1;
    QString key;
    ChatServer::Request request;
    int tries = 0;
    QPointer<ChatCall> reply;
};

VlmCheckRun::VlmCheckRun(Project *project, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_server(new ChatServer(this))
{
}

VlmCheckRun::~VlmCheckRun()
{
    m_run = 0;
    for (const std::shared_ptr<Work> &work : std::as_const(m_working)) {
        if (work->reply)
            work->reply->cancel();
    }
}

int VlmCheckRun::questionsFor(const Project &project, const QList<int> &frames, const VlmCheck::Options &options)
{
    int count = 0;
    for (int frame : frames)
        count += int(VlmCheck::targetsOn(project, frame, options).size());
    return count;
}

bool VlmCheckRun::start(const QList<int> &frames, const Setup &setup, QString *error)
{
    const auto refuse = [error](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    if (m_running)
        return refuse(tr("The check is running already."));
    if (!m_project->hasSource())
        return refuse(tr("Open a source first."));
    if (setup.options.isEmpty())
        return refuse(tr("Choose what is to be checked."));
    for (const ChatServer::Settings &server : {setup.first, setup.second.value_or(setup.first)}) {
        QString why;
        if (!ChatServer::mayAsk(server, &why))
            return refuse(why);
        if (server.model.isEmpty())
            return refuse(tr("Choose the model that looks at the images."));
    }
    m_judged.clear();
    for (int frame : frames) {
        for (const VlmCheck::Target &target : VlmCheck::targetsOn(*m_project, frame, setup.options))
            m_judged.append({target, std::nullopt, std::nullopt});
    }
    if (m_judged.isEmpty())
        return refuse(tr("There is nothing on these images to ask about."));
    m_setup = setup;
    m_summary = Summary();
    m_summary.images = int(frames.size());
    m_summary.targets = int(m_judged.size());
    m_findings.clear();
    m_queue.clear();
    for (int i = 0; i < m_judged.size(); ++i)
        m_queue.append(i);
    m_next = m_done = m_failuresInARow = m_unreadInARow = 0;
    m_second = false;
    m_running = true;
    m_imageOf = -1;
    ++m_run;
    loadMemory();
    m_clock.start();
    emit progress(0, int(m_queue.size()), false);
    QMetaObject::invokeMethod(this, &VlmCheckRun::next, Qt::QueuedConnection);
    return true;
}

QString VlmCheckRun::keyOf(const VlmCheck::Target &target, const QString &model) const
{
    // Everything that the answer depends on: when any of it changes, it is asked anew.
    QStringList parts{model, QString::number(int(target.ask)), m_project->frameLabel(target.frame), m_setup.options.about};
    if (!m_project->isVideoSource()) {
        const QFileInfo file(m_project->framePath(target.frame));
        parts << QString::number(file.size()) << QString::number(file.lastModified().toMSecsSinceEpoch());
    }
    const auto shapeText = [this](const AnnoShape &shape) {
        const LabelClass *label = std::as_const(*m_project).labelSchema().findClass(shape.labelId());
        const QRectF box = shape.boundingRect();
        return QStringLiteral("%1 %2 %3 %4 %5").arg(label ? label->trainingName() : QString()).arg(std::lround(box.x())).arg(std::lround(box.y()))
            .arg(std::lround(box.width())).arg(std::lround(box.height()));
    };
    for (const AnnoShape &shape : m_project->resolvedShapes(target.frame)) {
        if (target.ask == VlmCheck::Ask::Missing || shape.ref() == target.shape)
            parts << shapeText(shape);
    }
    if (target.ask == VlmCheck::Ask::Label || target.ask == VlmCheck::Ask::Missing) {
        for (const LabelClass &label : std::as_const(*m_project).labelSchema().classes())
            parts << label.trainingName();
    }
    if (target.ask == VlmCheck::Ask::Text) {
        const ImageText text = std::as_const(*m_project).annotationsAt(target.frame).texts().value(target.index);
        parts << text.text << text.answer;
    }
    if (target.ask == VlmCheck::Ask::Own)
        parts << m_setup.options.own.value(target.index).question << (m_setup.options.own.value(target.index).yesIsFinding ? "1" : "0");
    return QString::fromLatin1(QCryptographicHash::hash(parts.join(QChar(0x1f)).toUtf8(), QCryptographicHash::Sha1).toHex());
}

void VlmCheckRun::loadMemory()
{
    const QString source = QFileInfo(m_project->sourcePath()).absoluteFilePath();
    const QString path = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/asked/")
                         + QString::fromLatin1(QCryptographicHash::hash(source.toUtf8(), QCryptographicHash::Sha1).toHex()) + QStringLiteral(".jsonl");
    if (path == m_memoryPath)
        return;
    m_memoryPath = path;
    m_memory.clear();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return;
    while (!file.atEnd()) {
        const QJsonObject line = QJsonDocument::fromJson(file.readLine()).object();
        if (!line.isEmpty())
            m_memory.insert(line["key"].toString(), VlmCheck::Opinion::fromJson(line));
    }
}

void VlmCheckRun::remember(const QString &key, const VlmCheck::Opinion &opinion)
{
    m_memory.insert(key, opinion);
    QDir().mkpath(QFileInfo(m_memoryPath).absolutePath());
    QFile file(m_memoryPath);
    if (!file.open(QIODevice::Append))
        return;
    QJsonObject line = opinion.toJson();
    line["key"] = key;
    file.write(QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n');
}

void VlmCheckRun::next()
{
    const ChatServer::Settings &server = m_second ? *m_setup.second : m_setup.first;
    int fromMemory = 0;
    while (m_running && m_working.size() < std::max(1, server.atOnce) && m_next < m_queue.size()) {
        const int index = m_queue.at(m_next++);
        const VlmCheck::Target target = m_judged.at(index).target;
        auto work = std::make_shared<Work>();
        work->run = m_run;
        work->judged = index;
        work->key = keyOf(target, server.url + QLatin1Char(' ') + server.model);
        const auto known = m_memory.constFind(work->key);
        if (known != m_memory.constEnd()) {
            ++m_summary.remembered;
            take(work, *known);
            // The window should not stand still while thousands are remembered.
            if (++fromMemory >= 200) {
                QMetaObject::invokeMethod(this, &VlmCheckRun::next, Qt::QueuedConnection);
                return;
            }
            continue;
        }
        if (m_imageOf != target.frame) {
            m_image = m_project->frameAt(target.frame);
            m_imageOf = target.frame;
        }
        if (!m_image.isNull())
            work->request = VlmCheck::request(*m_project, m_image, target, m_setup.options);
        if (work->request.images.isEmpty()) {
            ++m_summary.failed;
            take(work, std::nullopt);
            continue;
        }
        m_working.append(work);
        ask(work);
    }
    if (m_running && m_working.isEmpty() && m_next >= m_queue.size()) {
        if (!m_second && m_setup.second)
            secondRound();
        else
            end();
    }
}

void VlmCheckRun::ask(const std::shared_ptr<Work> &work)
{
    ++m_summary.asked;
    // Both models are never at work at the same time.
    work->reply = m_server->ask(m_second ? *m_setup.second : m_setup.first, work->request, [this, work](const ChatServer::Answer &answer) {
        if (work->run != m_run)
            return;
        std::optional<VlmCheck::Opinion> opinion;
        if (answer.ok())
            opinion = VlmCheck::read(*m_project, answer.text, m_judged.at(work->judged).target, m_setup.options);
        if (answer.ok() && !opinion && ++work->tries < 2) {
            ask(work);   // not in the form asked for: once more
            return;
        }
        m_working.removeOne(work);
        if (opinion) {
            m_failuresInARow = m_unreadInARow = 0;
            remember(work->key, *opinion);
        } else {
            ++m_summary.failed;
            if (m_summary.problem.isEmpty())
                m_summary.problem = answer.ok() ? tr("the model's answer was not in the form asked for") : answer.error;
            if (!answer.ok() && ++m_failuresInARow >= 5) {
                m_summary.error = answer.error;
                end();
                return;
            }
            // A model that does not understand what is wanted does not learn it on the way, and it may cost money.
            if (answer.ok() && ++m_unreadInARow >= 5 && m_next < m_queue.size()) {
                m_summary.error = tr("%1 answers in a row could not be read. Choose another model.").arg(m_unreadInARow);
                end();
                return;
            }
        }
        take(work, opinion);
        next();
    });
}

void VlmCheckRun::take(const std::shared_ptr<Work> &work, const std::optional<VlmCheck::Opinion> &opinion)
{
    VlmCheck::Judged &judged = m_judged[work->judged];
    (m_second ? judged.second : judged.first) = opinion;
    ++m_done;
    emit progress(m_done, int(m_queue.size()), m_second);
}

void VlmCheckRun::secondRound()
{
    m_queue.clear();
    for (int i = 0; i < m_judged.size(); ++i) {
        const auto &first = m_judged.at(i).first;
        if (!first || first->verdict != VlmCheck::Verdict::Right)
            m_queue.append(i);
    }
    m_summary.doubted = int(m_queue.size());
    m_second = true;
    m_next = m_done = m_failuresInARow = m_unreadInARow = 0;
    m_imageOf = -1;
    if (!m_queue.isEmpty())
        emit progress(0, int(m_queue.size()), true);
    next();
}

void VlmCheckRun::stop()
{
    if (!m_running)
        return;
    m_summary.stopped = true;
    end();
}

void VlmCheckRun::abort()
{
    if (!m_running)
        return;
    m_judged.clear();
    stop();
}

void VlmCheckRun::end()
{
    m_running = false;
    ++m_run;
    const QList<std::shared_ptr<Work>> working = m_working;
    m_working.clear();
    for (const std::shared_ptr<Work> &work : working) {
        if (work->reply)
            work->reply->cancel();
    }
    m_image = QImage();
    m_imageOf = -1;
    m_summary.seconds = double(m_clock.elapsed()) / 1000.0;
    m_findings = VlmCheck::findings(*m_project, m_judged, m_setup.options, m_setup.first.model,
                                    m_setup.second ? m_setup.second->model : QString());
    emit finished();
}
