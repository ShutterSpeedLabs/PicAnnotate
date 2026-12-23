#include "draftwriter.h"

#include "draftprompts.h"
#include "modelmanager.h"

#include "../core/annotationcontroller.h"
#include "../core/project.h"
#include "../trackers/cvimageconvert.h"

#include <QFileInfo>
#include <QImage>
#include <QNetworkReply>

#include <algorithm>

namespace {

const char *const kFinderId = "ppocrv5-text-finder";
const char *const kReaderId = "ppocrv5-text-reader-devanagari";
const char *const kLettersFile = "ppocrv5-text-reader-devanagari.yml";

constexpr int kPhrasesAtOnce = 8;     // more numbers in one image confuse the model
constexpr int kMostProblems = 20;
constexpr int kGiveUpAfter = 3;       // images in a row where nothing could be asked

QString lettersPath()
{
    const QString reader = ModelManager::instance().localPath(QLatin1String(kReaderId));
    if (reader.isEmpty())
        return QString();
    const qsizetype slash = reader.lastIndexOf(QLatin1Char('/'));
    return reader.left(slash + 1) + QLatin1String(kLettersFile);
}

bool hasKind(const QVector<ImageText> &texts, ImageText::Kind kind, const QString &language = QString())
{
    return std::any_of(texts.begin(), texts.end(), [&](const ImageText &text) {
        return text.kind == kind && (language.isEmpty() || text.language == language);
    });
}

} // namespace

// One image on its way through the steps: the texts in each language, the words in
// the image, then the phrases, so many shapes at a time.
struct DraftWriter::Work
{
    quint64 run = 0;
    int frame = -1;
    QImage image;
    QString facts;
    QVector<ImageText> written;
    QStringList languagesLeft;
    bool wordsLeft = false;
    struct Shape
    {
        QString id;
        QRectF box;
        QString name;
    };
    QVector<Shape> shapesLeft;
    int asked = 0;
    int answered = 0;
    QPointer<QNetworkReply> reply;
    Draft draft;
};

DraftWriter::DraftWriter(Project *project, AnnotationController *annotations, QObject *parent)
    : QObject(parent)
    , m_project(project)
    , m_annotations(annotations)
    , m_server(new ChatServer(this))
    , m_readerThread(std::make_unique<QThreadPool>())
{
    m_readerThread->setMaxThreadCount(1);
}

DraftWriter::~DraftWriter()
{
    m_run = 0;
    for (const std::shared_ptr<Work> &work : std::as_const(m_working)) {
        if (work->reply) {
            work->reply->setProperty("cancelled", true);
            work->reply->abort();
        }
    }
    m_readerThread->clear();
    m_readerThread->waitForDone();
}

bool DraftWriter::readerReady(QString *reason)
{
    const ModelManager &models = ModelManager::instance();
    if (!models.isUsable(QLatin1String(kFinderId), reason) || !models.isUsable(QLatin1String(kReaderId), reason))
        return false;
    if (!QFileInfo::exists(lettersPath())) {
        if (reason)
            *reason = tr("The text reader's list of letters, %1, is missing beside it.").arg(QLatin1String(kLettersFile));
        return false;
    }
    return true;
}

bool DraftWriter::start(const QList<int> &frames, const Options &options, const ChatServer::Settings &server,
                        QString *error)
{
    const auto refuse = [error](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    if (m_running)
        return refuse(tr("Drafts are being written already."));
    if (frames.isEmpty() || options.isEmpty())
        return refuse(tr("There is nothing to write."));
    if (options.needsServer()) {
        QString why;
        if (!ChatServer::isLocal(QUrl(server.url), &why))
            return refuse(why);
        if (server.model.isEmpty())
            return refuse(tr("Choose the AI model that writes the drafts."));
        if ((options.captions || options.questions > 0 || options.phrases) && options.languages.isEmpty())
            return refuse(tr("Choose at least one language."));
    }
    if (options.words == Words::Reader) {
        QString why;
        if (!readerReady(&why))
            return refuse(why);
    }

    m_options = options;
    m_settings = server;
    m_queue = frames;
    m_total = int(frames.size());
    m_summary = Summary();
    m_failuresInARow = 0;
    m_running = true;
    ++m_run;
    m_clock.start();
    emit progress(0, m_total);
    QMetaObject::invokeMethod(this, &DraftWriter::next, Qt::QueuedConnection);
    return true;
}

void DraftWriter::stop()
{
    if (!m_running)
        return;
    m_summary.stopped = m_summary.error.isEmpty();
    m_queue.clear();
    m_finished.clear();
    const QList<std::shared_ptr<Work>> working = m_working;
    m_working.clear();
    for (const std::shared_ptr<Work> &work : working) {
        if (work->reply) {
            work->reply->setProperty("cancelled", true);
            work->reply->abort();
        }
    }
    end();
}

void DraftWriter::end()
{
    if (!m_running)
        return;
    m_running = false;
    ++m_run;
    emit finished();
}

double DraftWriter::secondsLeft() const
{
    if (!m_running || m_summary.frames == 0)
        return -1.0;
    return double(m_clock.elapsed()) / 1000.0 / m_summary.frames * (m_total - m_summary.frames);
}

// Takes up images until enough are being worked on.
void DraftWriter::next()
{
    if (m_holds > 0)
        return;
    const int atOnce = m_options.needsServer() ? std::max(1, m_settings.atOnce) : 1;
    while (m_running && m_working.size() < atOnce && !m_queue.isEmpty()) {
        auto work = std::make_shared<Work>();
        work->run = m_run;
        work->frame = m_queue.takeFirst();
        const FrameAnnotations &annotations = std::as_const(*m_project).annotationsAt(work->frame);
        work->written = annotations.texts();

        // What there is to do for this one.
        if (m_options.captions || m_options.questions > 0) {
            for (const QString &language : std::as_const(m_options.languages)) {
                const bool caption = m_options.captions
                                     && !(m_options.onlyMissing && hasKind(work->written, ImageText::Kind::Caption, language));
                const bool questions = m_options.questions > 0
                                       && !(m_options.onlyMissing
                                            && hasKind(work->written, ImageText::Kind::Question, language));
                if (caption || questions)
                    work->languagesLeft << language;
            }
        }
        work->wordsLeft = m_options.words != Words::None
                          && !(m_options.onlyMissing && hasKind(work->written, ImageText::Kind::Ocr));
        if (m_options.phrases) {
            for (const AnnoShape &shape : m_project->resolvedShapes(work->frame)) {
                const LabelClass *label = m_project->labelSchema().findClass(shape.labelId());
                // A track's shape is another one on every frame, so a phrase cannot stay with it.
                if (label && shape.trackId() < 0 && shape.text().isEmpty() && shape.type() != ShapeType::Keypoint)
                    work->shapesLeft.append({shape.id(), shape.rect(), label->trainingName()});
            }
        }
        if (work->languagesLeft.isEmpty() && !work->wordsLeft && work->shapesLeft.isEmpty()) {
            ++m_summary.frames;
            emit progress(m_summary.frames, m_total);
            continue;
        }

        work->image = m_project->frameAt(work->frame);
        m_working.append(work);
        if (work->image.isNull()) {
            work->draft.error = tr("the image could not be read");
            finishFrame(work);
            continue;
        }
        work->draft.imageSize = work->image.size();
        if (m_options.useLabels)
            work->facts = DraftPrompts::knownFacts(*m_project, work->frame);
        step(work);
    }
    if (m_running && m_working.isEmpty() && m_queue.isEmpty())
        end();
}

void DraftWriter::ask(const std::shared_ptr<Work> &work, const ChatServer::Request &request,
                      const std::function<void(const QString &)> &use)
{
    ++work->asked;
    work->reply = m_server->ask(m_settings, request, [this, work, request, use](const ChatServer::Answer &answer) {
        if (work->run != m_run)
            return;
        if (answer.cutOff && request.mostTokens < 8000) {
            // Not enough room for this one: once more, with plenty.
            ChatServer::Request roomier = request;
            roomier.mostTokens = 8000;
            --work->asked;
            ask(work, roomier, use);
            return;
        }
        if (answer.ok()) {
            ++work->answered;
            use(answer.text);
        } else {
            work->draft.problems << answer.error;
        }
        step(work);
    });
}

void DraftWriter::step(const std::shared_ptr<Work> &work)
{
    if (work->run != m_run || !m_running)
        return;

    if (!work->languagesLeft.isEmpty()) {
        DraftPrompts::Wanted wanted;
        wanted.language = work->languagesLeft.takeFirst();
        wanted.caption = m_options.captions
                         && !(m_options.onlyMissing && hasKind(work->written, ImageText::Kind::Caption, wanted.language));
        wanted.questions = m_options.onlyMissing && hasKind(work->written, ImageText::Kind::Question, wanted.language)
                               ? 0 : m_options.questions;
        wanted.about = m_options.about;
        wanted.facts = work->facts;
        wanted.written = work->written;
        ask(work, DraftPrompts::textsRequest(work->image, wanted), [this, work, wanted](const QString &answer) {
            QString problem;
            work->draft.texts += DraftPrompts::readTexts(answer, wanted, m_settings.model, &problem);
            if (!problem.isEmpty())
                work->draft.problems << problem;
        });
        return;
    }

    if (work->wordsLeft) {
        work->wordsLeft = false;
        if (m_options.words == Words::Reader) {
            readWithReader(work);
            return;
        }
        ask(work, DraftPrompts::wordsRequest(work->image, m_options.about), [this, work](const QString &answer) {
            QString problem;
            ImageText draft;
            draft.kind = ImageText::Kind::Ocr;
            draft.text = DraftPrompts::readWords(answer, &problem);
            draft.language = TextReader::languageOf(draft.text);
            draft.origin = TextOrigin::fromModel(m_settings.model);
            if (!draft.isEmpty())
                work->draft.texts << draft;
            if (!problem.isEmpty())
                work->draft.problems << problem;
        });
        return;
    }

    if (!work->shapesLeft.isEmpty()) {
        const QVector<Work::Shape> shapes = work->shapesLeft.mid(0, kPhrasesAtOnce);
        work->shapesLeft.remove(0, shapes.size());
        QVector<QRectF> boxes;
        QStringList names;
        for (const Work::Shape &shape : shapes) {
            boxes << shape.box;
            names << shape.name;
        }
        const QString language = m_options.languages.first();
        ask(work, DraftPrompts::phrasesRequest(work->image, boxes, names, language, m_options.about),
            [this, work, shapes, language](const QString &answer) {
                QString problem;
                const QMap<int, QString> phrases = DraftPrompts::readPhrases(answer, int(shapes.size()), language, &problem);
                for (auto it = phrases.begin(); it != phrases.end(); ++it) {
                    ShapeText text;
                    text.kind = ShapeText::Kind::Description;
                    text.text = it.value();
                    text.language = language;
                    text.origin = TextOrigin::fromModel(m_settings.model);
                    work->draft.phrases.append({shapes.at(it.key()).id, text});
                }
                if (!problem.isEmpty())
                    work->draft.problems << problem;
            });
        return;
    }

    finishFrame(work);
}

void DraftWriter::readWithReader(const std::shared_ptr<Work> &work)
{
    ModelManager &models = ModelManager::instance();
    TextReader::Config config;
    config.finderPath = models.localPath(QLatin1String(kFinderId));
    config.readerPath = models.localPath(QLatin1String(kReaderId));
    config.lettersPath = lettersPath();
    config.provider = models.preferredProvider();
    const QString key = QStringList{ModelManager::fileStamp(config.finderPath), ModelManager::fileStamp(config.readerPath),
                                    QString::number(int(config.provider))}.join(QLatin1Char('\n'));
    if (!m_reader || m_readerKey != key) {
        m_reader = std::make_shared<TextReader>();
        m_readerKey = key;
    }
    ++work->asked;
    const cv::Mat image = qImageToBgrMat(work->image);
    m_readerThread->start([this, work, image, config, reader = m_reader] {
        QString error;
        QVector<TextReader::Line> lines;
        if (reader->isLoaded() || reader->load(config, &error))
            lines = reader->read(image, TextReader::Options(), &error);
        QMetaObject::invokeMethod(this, [this, work, lines, error] {
            if (work->run != m_run)
                return;
            if (!error.isEmpty()) {
                work->draft.problems << error;
            } else {
                ++work->answered;
                if (!lines.isEmpty()) {
                    ImageText draft;
                    draft.kind = ImageText::Kind::Ocr;
                    draft.text = TextReader::joined(lines);
                    draft.language = TextReader::languageOf(draft.text);
                    draft.origin = TextOrigin::fromModel(QStringLiteral("PP-OCRv5"));
                    work->draft.texts << draft;
                    if (m_options.wordShapes)
                        work->draft.lines = lines;
                }
            }
            step(work);
        }, Qt::QueuedConnection);
    });
}

void DraftWriter::goOn()
{
    const QList<std::shared_ptr<Work>> finished = std::exchange(m_finished, {});
    for (const std::shared_ptr<Work> &work : finished) {
        if (work->run == m_run && m_running)
            finishFrame(work);
    }
    if (m_running)
        QMetaObject::invokeMethod(this, &DraftWriter::next, Qt::QueuedConnection);
}

void DraftWriter::finishFrame(const std::shared_ptr<Work> &work)
{
    if (m_holds > 0) {
        m_finished.append(work);
        return;
    }
    m_working.removeOne(work);
    ++m_summary.frames;
    Draft &draft = work->draft;

    // Nothing at all came back: the server is gone, or the model cannot do this.
    const bool nothingWorked = !draft.error.isEmpty() || (work->asked > 0 && work->answered == 0);
    if (nothingWorked && draft.error.isEmpty())
        draft.error = draft.problems.value(0);
    if (nothingWorked || !draft.problems.isEmpty()) {
        ++m_summary.failed;
        if (m_summary.problems.size() < kMostProblems) {
            draft.problems.removeDuplicates();
            m_summary.problems << tr("Image %1: %2").arg(work->frame + 1)
                                      .arg(nothingWorked ? draft.error : draft.problems.join(QStringLiteral("; ")));
        }
    }
    m_failuresInARow = nothingWorked && work->asked > 0 ? m_failuresInARow + 1 : 0;

    if (!draft.isEmpty() && work->frame < m_project->frameCount()) {
        const Summary added = apply(m_project, m_annotations, work->frame, draft, m_options.wordClass);
        m_summary.texts += added.texts;
        m_summary.phrases += added.phrases;
        m_summary.shapes += added.shapes;
        emit drafted(work->frame);
        if (!m_running)
            return;   // stopped by someone who was told of it
    }
    emit progress(m_summary.frames, m_total);

    if (m_failuresInARow >= kGiveUpAfter || (nothingWorked && m_total == 1)) {
        m_summary.error = draft.error;
        stop();
        return;
    }
    // Not directly: a reader that is quick would call this from within itself.
    QMetaObject::invokeMethod(this, &DraftWriter::next, Qt::QueuedConnection);
}

DraftWriter::Summary DraftWriter::apply(Project *project, AnnotationController *annotations, int frame,
                                        const Draft &draft, int wordClass)
{
    Summary added;
    // The user may have worked on the image meanwhile, so this adds to what is there now.
    FrameAnnotations updated = std::as_const(*project).annotationsAt(frame);
    QVector<ImageText> texts = updated.texts();
    for (const ImageText &text : draft.texts) {
        const bool there = std::any_of(texts.begin(), texts.end(), [&text](const ImageText &other) {
            return other.kind == text.kind && other.language == text.language && other.text == text.text;
        });
        if (there)
            continue;
        texts << text;
        ++added.texts;
    }
    updated.setTexts(texts);
    for (const auto &[id, text] : draft.phrases) {
        const int index = updated.indexOfShapeId(id);
        const AnnoShape *shape = updated.shapeAt(index);
        if (!shape || !shape->text().isEmpty())
            continue;
        AnnoShape changed = *shape;
        changed.setText(text);
        updated.replaceShapeAt(index, changed);
        ++added.phrases;
    }
    if (project->labelSchema().findClass(wordClass)) {
        for (const TextReader::Line &line : draft.lines) {
            AnnoShape shape = AnnoShape::makePolygon(line.corners, wordClass);
            if (const std::optional<AnnoShape> box = shape.asBoxIfRectangular(2.0))
                shape = *box;
            shape.setSource(ShapeSource::Predicted);
            ShapeText words;
            words.kind = ShapeText::Kind::Words;
            words.text = line.text;
            words.language = TextReader::languageOf(line.text);
            words.origin = TextOrigin::fromModel(QStringLiteral("PP-OCRv5"));
            shape.setText(words);
            updated.addShape(shape);
            ++added.shapes;
        }
    }
    if (added.texts + added.phrases + added.shapes == 0)
        return added;
    if (updated.status() == ReviewStatus::Unlabeled)
        updated.setStatus(ReviewStatus::InProgress);
    if (!updated.hasImageSize())
        updated.setImageSize(draft.imageSize);
    annotations->setFrameAnnotations(frame, updated, tr("Draft texts, image %1").arg(frame + 1));
    return added;
}

int DraftWriter::draftsOn(const Project &project, int frame)
{
    const FrameAnnotations &annotations = project.annotationsAt(frame);
    int drafts = 0;
    for (const ImageText &text : annotations.texts())
        drafts += text.origin.isDraft() ? 1 : 0;
    for (const AnnoShape &shape : annotations.shapes())
        drafts += !shape.text().isEmpty() && shape.text().origin.isDraft() ? 1 : 0;
    return drafts;
}

namespace {

// Calls `change` for the images with drafts, and stores what it made of them.
int changeDrafts(Project *project, AnnotationController *annotations, int frame, const QString &undoText,
                 const std::function<void(FrameAnnotations *)> &change)
{
    QList<int> frames;
    if (frame >= 0) {
        frames << frame;
    } else {
        for (int f = 0; f < project->frameCount(); ++f)
            frames << f;
    }
    int count = 0;
    bool open = false;
    for (int f : std::as_const(frames)) {
        const int drafts = DraftWriter::draftsOn(*project, f);
        if (drafts == 0)
            continue;
        if (!open)
            annotations->beginCompound(undoText);
        open = true;
        count += drafts;
        FrameAnnotations updated = std::as_const(*project).annotationsAt(f);
        change(&updated);
        annotations->setFrameAnnotations(f, updated, undoText);
    }
    if (open)
        annotations->endCompound();
    return count;
}

} // namespace

int DraftWriter::acceptDrafts(Project *project, AnnotationController *annotations, int frame)
{
    return changeDrafts(project, annotations, frame, tr("Accept drafts"), [](FrameAnnotations *frame) {
        QVector<ImageText> texts = frame->texts();
        for (ImageText &text : texts)
            text.origin.reviewed = true;
        frame->setTexts(texts);
        for (int i = 0; i < frame->shapes().size(); ++i) {
            AnnoShape shape = frame->shapes().at(i);
            if (shape.text().isEmpty() || !shape.text().origin.isDraft())
                continue;
            ShapeText text = shape.text();
            text.origin.reviewed = true;
            shape.setText(text);
            frame->replaceShapeAt(i, shape);
        }
    });
}

int DraftWriter::discardDrafts(Project *project, AnnotationController *annotations, int frame)
{
    return changeDrafts(project, annotations, frame, tr("Discard drafts"), [](FrameAnnotations *frame) {
        QVector<ImageText> texts;
        for (const ImageText &text : frame->texts()) {
            if (!text.origin.isDraft())
                texts << text;
        }
        frame->setTexts(texts);
        for (int i = int(frame->shapes().size()) - 1; i >= 0; --i) {
            AnnoShape shape = frame->shapes().at(i);
            if (shape.text().isEmpty() || !shape.text().origin.isDraft())
                continue;
            // A shape that the reader drew around a line is a draft with its words.
            if (shape.source() == ShapeSource::Predicted && shape.text().kind == ShapeText::Kind::Words) {
                frame->removeShapeAt(i);
                continue;
            }
            shape.setText(ShapeText());
            frame->replaceShapeAt(i, shape);
        }
        if (!frame->hasContent() && frame->status() == ReviewStatus::InProgress)
            frame->setStatus(ReviewStatus::Unlabeled);
    });
}
