// Predictions that are kept, wrong labels, similar images.
#define private public
#include "ai/imageindex.h"
#include "ai/labelmistakes.h"
#include "ui/mistakesdialog.h"
#include "ui/similardialog.h"
#undef private
#include "ai/autoannotator.h"
#include "ai/modelmanager.h"
#include "ai/predictioncontroller.h"
#include "ai/predictionstore.h"

static Prediction seenAs(const QString &name, const QRectF &box, float score = 0.9f)
{
    Prediction one;
    one.modelClassName = name;
    one.box = box;
    one.points = {box.topLeft(), box.bottomRight()};
    one.score = score;
    one.modelId = "test";
    return one;
}

static void freshProject(PicAnnotate &w, const QString &folder, int images)
{
    makeFolder(folder, images);
    CHECK(openFolder(w, folder));
    w.project.setLabelSchema(LabelSchema());
    w.project.setImageClasses({});
    w.annotations->notifyLabelSchemaChanged();
    w.annotations->clearHistory();
    w.unsavedOutsideUndo = false;
}

static void testKeptPredictions(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- predictions are kept with the project\n");
    const QString folder = tmp + "/kept";
    freshProject(w, folder, 6);
    CHECK(!w.hasUnsavedChanges());
    Prediction outlined = seenAs("car", QRectF(100.126, 50, 80, 40), 0.51237f);
    outlined.type = ShapeType::Polygon;
    outlined.points = {{100.126, 50}, {180, 50}, {180, 90}, {120, 90}};
    outlined.modelClassIndex = 2;
    w.predictionStore->setFramePredictions(1, {seenAs("person", QRectF(10, 20, 30, 60)), outlined});
    w.predictionStore->setFramePredictions(4, {seenAs("person", QRectF(1, 2, 30, 60), 0.05f)});
    for (int f : {0, 1, 2, 4})
        w.predictionStore->noteLookedAt(f, "a model");
    CHECK(w.hasUnsavedChanges() && w.isWindowModified());
    const QString file = tmp + "/kept.json";
    CHECK(w.saveProjectTo(file));
    CHECK(!w.hasUnsavedChanges() && !w.isWindowModified());

    CHECK(openFolder(w, tmp + "/frames"));
    CHECK(w.predictionStore->isEmpty() && w.predictionStore->lookedAt("a model").isEmpty());
    CHECK(w.openProjectFile(file));
    CHECK(w.predictionStore->frames() == QList<int>({1, 4}) && !w.hasUnsavedChanges());
    CHECK(w.predictionStore->lookedAt("a model") == QSet<int>({0, 1, 2, 4}));
    const QVector<Prediction> back = w.predictionStore->allPredictions(1);
    CHECK(back.size() == 2 && back.at(0).box == QRectF(10, 20, 30, 60) && !back.at(0).hasPolygon() && !back.at(0).id.isEmpty());
    CHECK(back.at(1).hasPolygon() && back.at(1).points.size() == 4 && std::fabs(back.at(1).points.first().x() - 100.13) < 1e-9
          && std::fabs(back.at(1).score - 0.5124f) < 1e-6f && back.at(1).modelClassIndex == 2 && back.at(1).modelId == "test");
    CHECK(w.predictionStore->visibleCount(4) == 0 && w.predictionStore->allPredictions(4).size() == 1);

    // An image that is gone takes its predictions along; the others stay with their images.
    CHECK(openFolder(w, tmp + "/frames"));
    CHECK(QFile::remove(folder + "/img0.png"));
    bool told = false;
    whenAsked([&told](QMessageBox *box) {
        told = box->text().contains("1 image(s) of this project are missing");
        box->accept();
    });
    CHECK(w.openProjectFile(file) && told);
    CHECK(w.predictionStore->frames() == QList<int>({0, 3}) && w.predictionStore->lookedAt("a model") == QSet<int>({0, 1, 3}));

    // Accepted ones are labels from then on.
    CHECK(w.predictionController->acceptFrame(0) == 2);
    CHECK(w.saveProjectTo(file));
    CHECK(w.openProjectFile(file) && w.predictionStore->frames() == QList<int>{3} && std::as_const(w.project).annotationsAt(0).shapes().size() == 2);

    // Switched off, they are neither saved nor asked about.
    AppSettings::setKeepPredictions(false);
    w.predictionStore->setFramePredictions(2, {seenAs("person", QRectF(10, 20, 30, 60))});
    CHECK(!w.hasUnsavedChanges() && w.saveProjectTo(file));
    CHECK(w.openProjectFile(file) && w.predictionStore->isEmpty());
    AppSettings::setKeepPredictions(true);

    // The recovery copy has them too, also in the middle of a run.
    w.predictionStore->setFramePredictions(2, {seenAs("person", QRectF(10, 20, 30, 60))});
    w.currentProjectPath.clear();       // as before the first save
    w.onAutoSaveTimeout();
    w.autoSavePool->waitForDone();
    QApplication::processEvents();
    CHECK(QFileInfo::exists(w.autoSavePath()));
    Project recovered;
    CHECK(recovered.loadProject(w.autoSavePath()).predictions.frames.keys() == QList<int>{2});
    w.removeAutoSave();
    w.currentProjectPath = file;

    const ModelManager &manager = ModelManager::instance();
    if (!manager.isUsable(manager.selectedModelId(ModelTask::Detection))) {
        std::printf("   left out: going on with a run (no detector here)\n");
        return;
    }
    // A run that was stopped goes on with what is left.
    w.predictionPanel->m_taskCombo->setCurrentIndex(w.predictionPanel->m_taskCombo->findData(int(ModelTask::Detection)));
    w.runModelOn({0, 1});
    CHECK(QTest::qWaitFor([&w] { return !w.autoAnnotator->isRunning(); }, 60000));
    CHECK(w.predictionStore->lookedAt(w.autoAnnotator->runKey()) == QSet<int>({0, 1}));
    int looked = -1;
    const auto counted = QObject::connect(w.autoAnnotator, &AutoAnnotator::started, &w, [&looked](int frames) { looked = frames; });
    whenAsked([](QMessageBox *box) {
        CHECK(box->objectName() == "goOnWithRun" && box->text().contains("2 of 5"));
        for (QAbstractButton *button : box->buttons()) {
            if (button->text().contains("3 Left")) {
                button->click();
                return;
            }
        }
        CHECK(false);
        box->reject();
    });
    w.onRunModelOnAllFramesRequested();
    CHECK(QTest::qWaitFor([&w] { return !w.autoAnnotator->isRunning(); }, 60000));
    CHECK(looked == 3 && w.predictionStore->lookedAt(w.autoAnnotator->runKey()).size() == 5);
    // Asked for something else, nothing was looked at yet.
    w.autoAnnotator->detectorOptions().confidenceThreshold += 0.1f;
    CHECK(w.predictionStore->lookedAt(w.autoAnnotator->runKey()).isEmpty());
    w.autoAnnotator->detectorOptions().confidenceThreshold -= 0.1f;
    QObject::disconnect(counted);
    w.autoAnnotator->release();
}

static void testMistakes(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- label mistakes\n");
    using Kind = LabelMistake::Kind;
    const auto labelOf = [](const QString &name) { return name == "car" ? 0 : name == "person" ? 1 : name == "truck" ? 2 : -1; };
    const auto rect = [](double x, double y, double a, double b, int label) { return AnnoShape::makeRect(QRectF(x, y, a, b), label); };
    const auto look = [&](const QVector<AnnoShape> &shapes, const QVector<Prediction> &found) {
        return LabelMistakes::onFrame(3, shapes, found, labelOf, {0, 1}, {});
    };
    const QRectF car(100, 100, 100, 60);
    CHECK(look({rect(100, 100, 100, 60, 0)}, {seenAs("car", car)}).isEmpty());
    CHECK(look({rect(103, 98, 100, 62, 0)}, {seenAs("car", car)}).isEmpty());   // nearly the same
    QVector<LabelMistake> all = look({}, {seenAs("car", car), seenAs("person", QRectF(5, 5, 20, 50), 0.4f), seenAs("dog", QRectF(200, 5, 20, 50))});
    CHECK(all.size() == 1 && all[0].kind == Kind::Missing && all[0].labelId == 0 && all[0].frame == 3 && all[0].shape.isEmpty());
    AnnoShape wrong = rect(100, 100, 100, 60, 0);
    all = look({wrong}, {seenAs("truck", car)});
    CHECK(all.size() == 1 && all[0].kind == Kind::OtherClass && all[0].shape == wrong.id() && all[0].labelId == 0 && all[0].found.modelClassName == "truck");
    CHECK(look({wrong}, {seenAs("truck", car), seenAs("car", car, 0.3f)}).isEmpty());   // it sees the car as well
    all = look({rect(100, 100, 160, 100, 0)}, {seenAs("car", car)});
    CHECK(all.size() == 1 && all[0].kind == Kind::Loose);
    CHECK(look({rect(100, 100, 160, 100, 0)}, {seenAs("car", car, 0.4f)}).isEmpty());   // not sure enough to object
    all = look({rect(100, 100, 100, 60, 0)}, {});
    CHECK(all.size() == 1 && all[0].kind == Kind::NothingThere);
    CHECK(look({rect(100, 100, 100, 60, 2)}, {}).isEmpty());      // a class that the model does not know
    CHECK(look({rect(100, 100, 10, 8, 0)}, {}).isEmpty());        // too small to be doubted
    CHECK(look({rect(100, 100, 100, 60, 0)}, {seenAs("car", car, 0.12f)}).isEmpty());   // it sees at least something
    // Hidden ones are doubted less, large ones more.
    AnnoShape hidden = rect(100, 100, 100, 60, 0);
    hidden.setAttribute(kOccludedAttribute, true);
    CHECK(look({hidden}, {})[0].likely < look({rect(100, 100, 100, 60, 0)}, {})[0].likely);
    CHECK(look({rect(100, 100, 40, 40, 0)}, {})[0].likely < look({rect(100, 100, 200, 200, 0)}, {})[0].likely);
    // Inside of a crowd nobody drew each one.
    AnnoShape crowd = rect(0, 0, 400, 300, 1);
    crowd.setAttribute(ShapeAttribute::kCrowd, 1);
    CHECK(look({crowd}, {seenAs("person", QRectF(50, 50, 20, 50))}).isEmpty());
    // Two next to each other: each label takes the one that is closest to it.
    CHECK(look({rect(100, 100, 100, 60, 0), rect(150, 100, 100, 60, 0)}, {seenAs("car", QRectF(151, 100, 100, 60)), seenAs("car", QRectF(99, 100, 100, 60))}).isEmpty());
    // Points and lines are not boxes.
    CHECK(look({AnnoShape::makeKeypoint({5, 5}, 0)}, {}).isEmpty());

    freshProject(w, tmp + "/mistakes", 4);
    LabelSchema &schema = w.project.labelSchema();
    const int carId = schema.addClass("car", Qt::red), personId = schema.addClass("person", Qt::blue);
    w.annotations->notifyLabelSchemaChanged();
    CHECK(LabelMistakeRun::labelledFrames(w.project).isEmpty());
    w.annotations->addShape(0, rect(100, 100, 100, 60, carId));
    w.annotations->addShape(0, rect(300, 100, 160, 100, carId));
    w.annotations->addShape(1, rect(50, 50, 60, 90, personId));
    AnnoShape followed = rect(10, 10, 50, 50, carId);
    const int track = w.annotations->startTrack(2, followed, ShapeType::Rect);
    CHECK(LabelMistakeRun::labelledFrames(w.project) == QList<int>({0, 1, 2}));
    const auto shapesOn = [&w](int f) { return std::as_const(w.project).resolvedShapes(f); };
    QVector<LabelMistake> list;
    LabelMistake one;
    one.frame = 0; one.kind = Kind::OtherClass; one.shape = LabelMistakes::refOf(shapesOn(0)[0]); one.labelId = carId;
    one.found = seenAs("person", QRectF(100, 100, 100, 60)); list << one;
    one.kind = Kind::Loose; one.shape = LabelMistakes::refOf(shapesOn(0)[1]); one.found = seenAs("car", QRectF(300, 100, 100, 60)); list << one;
    one.kind = Kind::Missing; one.frame = 3; one.shape.clear(); one.found = seenAs("car", QRectF(5, 5, 60, 40)); list << one;
    one.kind = Kind::NothingThere; one.frame = 1; one.labelId = personId; one.shape = LabelMistakes::refOf(shapesOn(1)[0]); one.found = {}; list << one;
    one.kind = Kind::OtherClass; one.frame = 2; one.labelId = carId; one.shape = LabelMistakes::refOf(shapesOn(2)[0]); one.found = seenAs("person", QRectF(10, 10, 50, 50)); list << one;
    CHECK(one.shape == QString("track:%1").arg(track));

    action(w, "actionFind_Mistakes")->trigger();
    CHECK(w.mistakesDialog && w.mistakesDialog->isVisible());
    MistakesDialog &dialog = *w.mistakesDialog;
    dialog.setMistakes(list, {});
    QApplication::processEvents();
    CHECK(dialog.m_list->count() == 5 && dialog.m_kinds->count() == 5 && !dialog.m_take->isEnabled());
    keepShot(dialog, "mistakes.png");
    dialog.m_list->setCurrentRow(0);
    CHECK(w.project.currentIndex() == 0 && w.ui->graphicsView->selectedShapeIndices() == QVector<int>{0} && w.suggestionFrame == 0);
    CHECK(dialog.m_take->text() == "Make It person");
    dialog.m_take->click();
    CHECK(shapesOn(0)[0].labelId() == personId && dialog.m_list->count() == 4);
    CHECK(dialog.current() && dialog.current()->kind == Kind::Loose);   // on to the next
    dialog.m_take->click();
    CHECK(shapesOn(0)[1].rect() == QRectF(300, 100, 100, 60));
    CHECK(w.project.currentIndex() == 3);
    dialog.m_take->click();
    CHECK(shapesOn(3).size() == 1 && shapesOn(3)[0].rect() == QRectF(5, 5, 60, 40) && shapesOn(3)[0].source() == ShapeSource::Predicted);
    CHECK(dialog.m_take->text() == "Delete the Label");
    const QString right = dialog.current()->key();
    dialog.m_right->click();
    CHECK(shapesOn(1).size() == 1 && w.rightLabels.contains(right));
    dialog.m_take->click();
    CHECK(shapesOn(2)[0].labelId() == personId && dialog.count() == 0 && dialog.m_note->text().contains("last"));
    CHECK(w.suggestionFrame < 0);
    for (int i = 0; i < 4; ++i)
        w.annotations->undoStack()->undo();
    CHECK(shapesOn(0)[0].labelId() == carId && shapesOn(0)[1].rect().width() == 160 && shapesOn(3).isEmpty() && shapesOn(2)[0].labelId() == carId);
    // What was found right does not come back.
    dialog.setMistakes(list, w.rightLabels);
    CHECK(dialog.count() == 4 && dialog.m_kinds->findData(int(Kind::NothingThere)) < 0);
    // Deleted meanwhile: nothing happens to another label.
    w.annotations->deleteShape(0, 0);
    dialog.m_list->setCurrentRow(0);
    const int before = w.annotations->undoStack()->count();
    dialog.m_take->click();
    CHECK(w.annotations->undoStack()->count() == before && dialog.count() == 3);

    const ModelManager &manager = ModelManager::instance();
    if (manager.isUsable(manager.selectedModelId(ModelTask::Detection))) {
        // On plain images the model sees nothing: every label that is large enough is doubted.
        dialog.m_by->setCurrentIndex(0);
        dialog.findChild<QPushButton *>("mistakesLook")->click();
        CHECK(w.mistakeRun->isRunning());
        CHECK(QTest::qWaitFor([&w] { return !w.mistakeRun->isRunning(); }, 60000));
        QApplication::processEvents();
        CHECK(dialog.count() == 2 && dialog.m_mistakes[0].kind == Kind::NothingThere && !w.runInProgress && !w.runProgress);
        CHECK(w.predictionStore->isEmpty());   // it kept to itself
    } else {
        std::printf("   left out: a run (no detector here)\n");
    }
    dialog.close();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK(!w.mistakesDialog);
}

static void testSimilar(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- similar images\n");
    ImageIndex index;
    CHECK(index.isEmpty() && index.mostDifferent(3, {}).isEmpty() && index.like({1, 0}, 3).isEmpty());
    const auto direction = [](double degrees) { const double a = degrees * 3.14159265 / 180; return QVector<float>{float(std::cos(a)), float(std::sin(a))}; };
    const QList<double> degrees{0, 2, 4, 90, 92, 180};
    for (int i = 0; i < degrees.size(); ++i)
        index.set(i * 10, direction(degrees[i]), "s");
    CHECK(index.size() == 6 && index.isCurrent(10, "s") && !index.isCurrent(10, "t") && !index.isCurrent(11, "s"));
    const auto close = index.like(direction(1.9), 3);
    CHECK(close.size() == 3 && close[0].frame == 10 && close[1].frame == 0 && close[2].frame == 20 && close[0].likeness > 0.999f);
    CHECK(index.like(direction(0), 2, {0})[0].frame == 10 && index.like(direction(0), 100).size() == 6);
    // One of each kind before a second of any.
    const QList<int> different = index.mostDifferent(3, {});
    QSet<int> kinds;
    for (int f : different)
        kinds.insert(f < 30 ? 0 : f < 50 ? 1 : 2);
    CHECK(different.size() == 3 && kinds.size() == 3);
    CHECK(index.mostDifferent(1, {0, 50}) == QList<int>{30} || index.mostDifferent(1, {0, 50}) == QList<int>{40});
    CHECK(index.mostDifferent(100, {0}).size() == 5);
    const QString path = tmp + "/deep/er/x.index";
    CHECK(index.save(path, "m 1", [](int f) { return QString("f%1").arg(f); }));
    ImageIndex read;
    CHECK(!read.load(path, "m 2", [](const QString &) { return 0; }) && read.isEmpty());   // another model
    CHECK(read.load(path, "m 1", [](const QString &n) { return n == "f10" ? -1 : n.mid(1).toInt() + 1; }));
    CHECK(read.size() == 5 && read.isCurrent(21, "s") && std::fabs(read.vectorOf(31)[1] - 1.0f) < 1e-3f);
    { QFile broken(path); CHECK(broken.open(QIODevice::ReadWrite)); broken.resize(broken.size() - 5); }
    CHECK(read.load(path, "m 1", [](const QString &n) { return n.mid(1).toInt(); }) && read.size() == 5);

    // The real thing, with the CLIP that is built in.
    const QString folder = tmp + "/similar";
    QDir().mkpath(folder);
    for (int i = 0; i < 9; ++i) {
        QImage image(320, 240, QImage::Format_RGB32);
        image.fill(i < 3 ? Qt::white : i < 6 ? QColor(20, 120, 30) : Qt::black);
        QPainter p(&image);
        p.setRenderHint(QPainter::Antialiasing);
        if (i < 3) { p.setBrush(Qt::red); p.setPen(Qt::NoPen); p.drawEllipse(80 + i * 12, 50 + i * 5, 130, 130); }
        else if (i < 6) { p.setPen(QPen(Qt::yellow, 14)); for (int k = -1; k < 8; ++k) p.drawLine(k * 45 + i * 4, 0, k * 45 + 60, 240); }
        else { p.setPen(Qt::white); QFont font = p.font(); font.setPixelSize(70); font.setBold(true); p.setFont(font); p.drawText(image.rect(), Qt::AlignCenter, QString("STOP").left(4)); p.fillRect(0, i, 20, 20, Qt::blue); }
        p.end();
        CHECK(image.save(folder + QString("/s%1.png").arg(i)));
    }
    CHECK(openFolder(w, folder));
    w.project.setLabelSchema(LabelSchema());
    ImageClassSet classes;
    const int round = classes.schema.addClass("round", Qt::red), sign = classes.schema.addClass("sign", Qt::blue);
    w.project.setImageClasses(classes);
    w.annotations->notifyLabelSchemaChanged();
    CHECK(w.similarImages->stillToLookAt() == 9);
    action(w, "actionFind_Similar")->trigger();
    CHECK(w.similarDialog && w.similarDialog->m_note->text().contains("9 image"));
    if (!w.similarDialog)
        return;
    SimilarDialog &dialog = *w.similarDialog;
    const auto ask = [&](SimilarImages::Question::Kind kind, int count, const QString &words = {}) {
        dialog.m_kind->setCurrentIndex(dialog.m_kind->findData(int(kind)));
        dialog.m_words->setText(words);
        dialog.m_count->setValue(count);
        dialog.m_ask->click();
        CHECK(QTest::qWaitFor([&w] { return !w.similarImages->isRunning(); }, 60000));
        QTest::qWait(50);
        QList<int> frames;
        for (int i = 0; i < dialog.m_list->count(); ++i)
            frames << dialog.m_list->item(i)->data(Qt::UserRole).toInt();
        return frames;
    };
    const auto sorted = [](QList<int> list) { std::sort(list.begin(), list.end()); return list; };
    using Q = SimilarImages::Question::Kind;
    w.onFrameRequested(1);
    CHECK(sorted(ask(Q::LikeFrame, 2)) == QList<int>({0, 2}));
    CHECK(w.similarImages->stillToLookAt() == 0 && !w.runInProgress && !w.runProgress && w.project.currentIndex() == 1);
    CHECK(sorted(ask(Q::Words, 3, "a red circle")) == QList<int>({0, 1, 2}));
    CHECK(sorted(ask(Q::Words, 3, "a sign with the word stop")) == QList<int>({6, 7, 8}));
    QList<int> first = ask(Q::MostDifferent, 3);
    kinds.clear();
    for (int f : std::as_const(first))
        kinds.insert(f / 3);
    CHECK(first.size() == 3 && kinds.size() == 3);
    keepShot(dialog, "similar.png");
    // Two of the kinds are labelled: the third comes first.
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(10, 10, 50, 50), w.project.labelSchema().addClass("thing", Qt::red)));
    w.annotations->addShape(7, AnnoShape::makeRect(QRectF(10, 10, 50, 50), 0));
    first = ask(Q::MostDifferent, 1);
    CHECK(first.size() == 1 && first[0] / 3 == 1);

    // To the frame list, and a class for all of them.
    ask(Q::Words, 3, "a red circle");
    dialog.m_only->click();
    CHECK(w.framePanel->m_proxy->rowCount() == 3 && w.framePanel->m_statusFilter->currentText() == "a red circle (3)");
    CHECK(dialog.m_classes->count() == 2);
    dialog.m_classes->setCurrentIndex(dialog.m_classes->findData(round));
    dialog.m_give->click();
    const auto classesOf = [&w](int f) { return std::as_const(w.project).annotationsAt(f).imageClasses(); };
    CHECK(classesOf(0) == QVector<int>{round} && classesOf(1) == QVector<int>{round} && classesOf(2) == QVector<int>{round} && classesOf(3).isEmpty());
    dialog.m_list->item(1)->setSelected(true);
    dialog.m_classes->setCurrentIndex(dialog.m_classes->findData(sign));
    dialog.m_give->click();
    int both = 0;
    for (int f = 0; f < 3; ++f)
        both += classesOf(f).size() == 2 ? 1 : 0;
    CHECK(both == 1);
    w.annotations->undoStack()->undo();
    w.annotations->undoStack()->undo();
    CHECK(classesOf(0).isEmpty() && classesOf(1).isEmpty());

    // Kept for the next time, and an image that has changed is looked at again.
    QPointer<SimilarDialog> closed = w.similarDialog;
    CHECK(openFolder(w, tmp + "/frames"));
    CHECK(w.framePanel->m_statusFilter->findText("a red circle (3)") < 0 && w.framePanel->m_proxy->rowCount() == 5);
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK(!closed);
    { QImage other(320, 240, QImage::Format_RGB32); other.fill(Qt::cyan); CHECK(other.save(folder + "/s4.png")); }
    CHECK(openFolder(w, folder) && w.similarImages->stillToLookAt() == 1);
    CHECK(QDir(folder).entryList(QDir::Files).size() == 9);   // nothing of ours beside the images
    QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/similar").removeRecursively();
}
