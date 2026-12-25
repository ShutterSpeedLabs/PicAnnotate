// Work that another command could throw away, or write into the wrong project.
#include "trackers/objecttracker.h"
#define private public
#include "trackers/trackcontroller.h"
#include "ui/datasetwizard.h"
#undef private

// Presses a button of the next message box, and keeps what it said.
static void answerNext(QMessageBox::StandardButton button, QString *said = nullptr)
{
    whenAsked([button, said](QMessageBox *box) {
        if (said)
            *said = box->text();
        box->button(button)->click();
    });
}

static int newClasses(PicAnnotate &w, const QStringList &names)
{
    w.project.setLabelSchema(LabelSchema());
    int first = -1;
    for (const QString &name : names) {
        const int id = w.project.labelSchema().addClass(name, Qt::red);
        first = first < 0 ? id : first;
    }
    w.annotations->notifyLabelSchemaChanged();
    w.labelPanel->refresh();
    w.annotations->clearHistory();
    return first;
}

static void testNewSourceKeepsWork(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- a new source: unsaved work is asked about, answers stay with their project\n");
    const QString here = tmp + "/keep_a", there = tmp + "/keep_b";
    makeFolder(here, 3);
    makeFolder(there, 4);
    CHECK(openFolder(w, here));
    const int car = newClasses(w, {"car"});

    // The images that the Create Dataset wizard wrote.
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(10, 10, 50, 40), car));
    answerNext(QMessageBox::Cancel);
    CHECK(!w.openCreatedDataset(there) && w.project.frameCount() == 3 && shapesOn(w, 0) == 1 && w.hasUnsavedChanges());
    answerNext(QMessageBox::Discard);
    CHECK(w.openCreatedDataset(there) && w.project.frameCount() == 4 && shapesOn(w, 0) == 0 && !w.hasUnsavedChanges());

    // A labelling screen whose answer is ticked, without Next.
    Screen screen;
    screen.id = "light";
    screen.name = "Light";
    ScreenPart image, choice;
    image.kind = ScreenPart::Kind::Image;
    image.cells = QRect(0, 0, 8, 12);
    choice.kind = ScreenPart::Kind::Choice;
    choice.name = "light";
    choice.title = "Which light?";
    choice.cells = QRect(8, 0, 4, 3);
    choice.options = QStringList{"day", "night"};
    choice.imageClass = true;
    screen.parts = {image, choice};
    const auto start = [&] {
        CHECK(openFolder(w, here));
        w.project.setImageClasses(ImageClassSet());
        w.project.screens().setScreen(screen);
        w.openScreen(screen, false);
        QApplication::processEvents();
        CHECK(w.screenWindow && w.screenWindow->current() == 0 && !w.hasUnsavedChanges());
        QTest::keyClick(w.screenWindow, Qt::Key_2);
        CHECK(w.screenWindow->m_view->answers()["light"].toString() == "night");
    };
    start();
    answerNext(QMessageBox::Cancel);
    CHECK(!w.openCreatedDataset(there));                             // it is unsaved work of this project
    CHECK(std::as_const(w.project).screens().answers.value("light").size() == 1 && std::as_const(w.project).annotationsAt(0).imageClasses().size() == 1);
    answerNext(QMessageBox::Discard);
    CHECK(w.openCreatedDataset(there) && std::as_const(w.project).screens().answers.isEmpty() && std::as_const(w.project).annotationsAt(0).imageClasses().isEmpty());
    CHECK(!w.hasUnsavedChanges());
    QApplication::processEvents();
    // An agent opens a source without that question: nothing of the old one goes into it either.
    start();
    CHECK(openFolder(w, there) && w.ui->graphicsView->window() == &w);
    CHECK(std::as_const(w.project).screens().answers.isEmpty() && std::as_const(w.project).annotationsAt(0).imageClasses().isEmpty() && !w.hasUnsavedChanges());
    // Questions about answers of models: the new project has none of them.
    CHECK(openFolder(w, here));
    Comparison one;
    one.id = "q";
    one.image = "img0.png";
    one.answers = {{"First", "a"}, {"Second", "b"}};
    w.project.screens().comparisons.append(one);
    w.openScreen(Screen::ready()[1], false);
    QApplication::processEvents();
    CHECK(w.screenWindow && w.screenWindow->itemCount() == 1);
    QTest::keyClick(w.screenWindow, Qt::Key_1);
    CHECK(openFolder(w, there) && std::as_const(w.project).screens().comparisons.isEmpty());
    CHECK(w.ui->graphicsView->window() == &w);
}

static void testSaveBesideImages(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- Save Directory: labels that are there already are not replaced without a question\n");
    const QString folder = tmp + "/beside", file = folder + "/annotations.json";
    makeFolder(folder, 2);
    CHECK(openFolder(w, folder));
    w.currentProjectPath.clear();
    const int car = newClasses(w, {"car"});
    const auto kept = [&] {
        Project saved;
        return saved.loadProject(file).ok ? int(saved.resolvedShapes(0).size()) : -1;
    };
    QString said;
    for (int times = 1; times <= 2; ++times) {   // the second time it is the project's own file
        w.annotations->addShape(0, AnnoShape::makeRect(QRectF(10 * times, 10, 50, 40), car));
        answerNext(QMessageBox::Ok, &said);
        w.on_actionSave_Directory_triggered();
        CHECK(said.startsWith("Saved to") && kept() == times && w.currentProjectPath == file);
    }
    // The folder again, without them.
    CHECK(openFolder(w, folder));
    w.currentProjectPath.clear();
    w.annotations->addShape(1, AnnoShape::makeRect(QRectF(10, 10, 50, 40), car));
    answerNext(QMessageBox::No, &said);
    w.on_actionSave_Directory_triggered();
    CHECK(said.contains("annotations.json") && said.contains("Save As") && kept() == 2);
    CHECK(w.currentProjectPath.isEmpty() && w.hasUnsavedChanges());
    whenAsked([](QMessageBox *box) {
        answerNext(QMessageBox::Ok);
        box->button(QMessageBox::Yes)->click();
    });
    w.on_actionSave_Directory_triggered();
    CHECK(kept() == 0 && w.currentProjectPath == file && !w.hasUnsavedChanges());
}

static void testCopiesAreObjects(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- a copy of an object of several parts is an object of its own\n");
    const QString folder = tmp + "/parts";
    makeFolder(folder, 3);
    CHECK(openFolder(w, folder));
    const int car = newClasses(w, {"car"});
    const QLatin1String key(ShapeAttribute::kObjectGroup);
    const auto part = [&](double x, const char *number) {
        AnnoShape shape = AnnoShape::makePolygon({{x, 10}, {x + 30, 10}, {x + 30, 40}}, car);
        shape.setAttribute(key, QString::fromLatin1(number));
        return shape;
    };
    const auto numbers = [&](int frame) {
        QStringList all;
        for (const AnnoShape &shape : w.project.resolvedShapes(frame))
            all << shape.attributes().value(key).toString();
        return all;
    };
    w.annotations->addShape(0, part(10, "1"));
    w.annotations->addShape(0, part(60, "1"));
    w.annotations->addShape(1, part(200, "1"));
    w.displayCurrentFrame();
    w.ui->graphicsView->selectShapes({0, 1});
    w.duplicateSelection();
    CHECK(numbers(0) == QStringList({"1", "1", "2", "2"}));
    w.onFrameRequested(1);
    w.repeatPreviousFrame();
    CHECK(numbers(1) == QStringList({"1", "3", "3", "2", "2"}));

    // The parts of another person's object, taken one at a time.
    w.theirObjects.clear();
    LabelMistake missing;
    missing.kind = LabelMistake::Kind::Missing;
    missing.frame = 1;
    missing.labelId = car;
    missing.theirs = part(300, "1");
    CHECK(w.correctMistake(missing));
    missing.theirs = part(400, "1");
    CHECK(w.correctMistake(missing));
    CHECK(numbers(1) == QStringList({"1", "3", "3", "2", "2", "4", "4"}));
    w.annotations->clearHistory();
}

// As if the tracker went through the images, without its model and without a step.
static void pretendToTrack(PicAnnotate &w)
{
    w.trackController->m_timer->start(1000 * 1000);
    emit w.trackController->trackingStarted(0);
}

static void testWhileTracking(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- while the tracker runs: the image is its own, and nothing reads what it writes\n");
    const QString folder = tmp + "/tracked", file = tmp + "/tracked.json";
    makeFolder(folder, 4);
    CHECK(openFolder(w, folder));
    const int car = newClasses(w, {"car"});
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(10, 10, 50, 40), car));
    CHECK(w.saveProjectTo(file));
    w.onFrameRequested(0);

    pretendToTrack(w);
    w.onFrameRequested(2);
    emit w.trackPanel->frameRequested(3);
    action(w, "actionNext_Unannotated")->trigger();
    CHECK(w.project.currentIndex() == 0 && w.trackController->isTracking());
    w.trackController->stop();
    w.onFrameRequested(2);
    CHECK(w.project.currentIndex() == 2);

    // Everything that reads the project on a thread stops it first.
    const auto stops = [&](const std::function<void()> &work) {
        pretendToTrack(w);
        work();
        const bool stopped = !w.trackController->isTracking();
        w.trackController->stop();
        return stopped && !w.runInProgress;
    };
    QString error;
    LabelComparison::Result result;
    CHECK(stops([&] { CHECK(w.holdProjectStill() != nullptr); }));
    CHECK(stops([&] { CHECK(w.saveVersion("one", QString(), &error)); }));
    CHECK(stops([&] { CHECK(w.compareLabelsWith(file, &result, &error)); }));
    CHECK(stops([&] { w.runDatasetCheck(DatasetCheck::Options()); }));
    delete w.explorer;   // that of an earlier test may still be waiting for it
    CHECK(stops([&] { CHECK(w.openExplorer(ExplorerWindow::Statistics)); }));
    w.explorer->showPage(ExplorerWindow::Quality);
    CHECK(stops([&] { w.explorer->checkQuality(); }));
    w.explorer->close();

    // The question about unsaved work covers what was tracked, and a new source has no tracker.
    CHECK(stops([&] { CHECK(w.confirmDiscardChanges()); }));
    CHECK(stops([&] { CHECK(openFolder(w, folder)); }));
}

static void testImportOtherImages(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- Import Dataset for other images: its classes only\n");
    const QString here = tmp + "/import_a", there = tmp + "/import_b";
    makeFolder(here, 2);
    QDir().mkpath(there);
    QImage image(64, 48, QImage::Format_RGB32);
    image.fill(Qt::gray);
    CHECK(image.save(there + "/other.png"));
    CHECK(openFolder(w, here));
    const int car = newClasses(w, {"car", "bus"});
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(10, 10, 50, 40), car));
    const auto names = [&] {
        QStringList all;
        for (const LabelClass &label : std::as_const(w.project).labelSchema().classes())
            all << label.name;
        return all;
    };

    ImportedDataset dataset;
    const int dog = dataset.schema.addClass("dog", Qt::blue);
    dataset.imageFileNames = QStringList{"other.png"};
    dataset.byFileName["other.png"].addShape(AnnoShape::makeRect(QRectF(5, 5, 20, 20), dog));
    IoReport read;
    read.ok = true;
    // Its images are not there: nothing changes.
    CHECK(!w.applyImportedDataset(dataset, ImportOptions(), "YOLO", read).ok);
    CHECK(names() == QStringList({"car", "bus"}) && shapesOn(w, 0) == 1 && w.hasUnsavedChanges() && w.annotations->undoStack()->canUndo());
    dataset.imageDirectory = there;
    CHECK(w.applyImportedDataset(dataset, ImportOptions(), "YOLO", read).ok);
    CHECK(names() == QStringList{"dog"} && w.project.frameCount() == 1 && shapesOn(w, 0) == 1 && w.hasUnsavedChanges());
    // Into the images that are open the classes are added, as before.
    dataset.schema = LabelSchema();
    const int cat = dataset.schema.addClass("cat", Qt::green);
    dataset.byFileName.clear();
    dataset.byFileName["other.png"].addShape(AnnoShape::makeRect(QRectF(5, 5, 20, 20), cat));
    CHECK(w.applyImportedDataset(dataset, ImportOptions(), "YOLO", read).ok && names() == QStringList({"dog", "cat"}));
    w.annotations->clearHistory();
}

static void testPasteIntoOtherProject(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- shapes pasted into another project keep their class by its name\n");
    const QString here = tmp + "/paste_a", there = tmp + "/paste_b";
    makeFolder(here, 2);
    makeFolder(there, 2);
    CHECK(openFolder(w, here));
    const int car = newClasses(w, {"car", "bus"});
    const int bus = std::as_const(w.project).labelSchema().findClassByName("bus")->id;
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(10, 10, 50, 40), car));
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(90, 10, 50, 40), bus));
    w.displayCurrentFrame();
    w.ui->graphicsView->selectShapes({0, 1});
    w.copySelection();

    CHECK(openFolder(w, there));
    newClasses(w, {"person", "Bus"});
    const int theirBus = std::as_const(w.project).labelSchema().findClassByName("Bus")->id;
    w.pasteClipboard();
    const QVector<AnnoShape> pasted = w.project.resolvedShapes(0);
    CHECK(pasted.size() == 2 && pasted[0].labelId() == -1 && pasted[1].labelId() == theirBus);
    CHECK(pasted.size() == 2 && pasted[0].rect() == QRectF(10, 10, 50, 40));      // not beside anything of its own
    CHECK(w.statusBar()->currentMessage().contains("car") && !w.statusBar()->currentMessage().contains("bus"));
    // With nothing selected there is nothing to duplicate, whatever was copied before.
    w.ui->graphicsView->selectShapes({});
    w.duplicateSelection();
    CHECK(shapesOn(w, 0) == 2);
    w.annotations->clearHistory();
}

static void testWizardAgain(const QString &tmp)
{
    std::printf("-- Create Dataset: back and again after a try that failed\n");
    const QString empty = tmp + "/wizard_empty", images = tmp + "/wizard_images";
    QDir().mkpath(empty);
    makeFolder(images, 3, QSize(64, 48));
    DatasetWizard wizard;
    wizard.addSource({IngestSource::Kind::ImageFolder, empty});
    wizard.m_outputEdit->setText(tmp + "/wizard_out");
    wizard.show();
    const auto back = [&] { return wizard.button(QWizard::BackButton)->isVisibleTo(&wizard) && wizard.button(QWizard::BackButton)->isEnabled(); };
    const auto about = [&] { return wizard.page(DatasetWizard::RunPage)->subTitle(); };
    for (int page = 0; page < 3; ++page)
        wizard.next();
    CHECK(wizard.currentId() == DatasetWizard::RunPage);
    CHECK(QTest::qWaitFor([&] { return !wizard.m_running; }, 20000));
    CHECK(!wizard.report().ok && back() && !wizard.button(QWizard::FinishButton)->isEnabled() && about().startsWith("Nothing was written"));

    // As it ends after Stop: what is there already is said.
    BuildReport stopped;
    stopped.cancelled = true;
    stopped.framesWritten = 7;
    stopped.imageDirectory = tmp + "/wizard_out/images";
    wizard.onBuildFinished(stopped);
    CHECK(about().startsWith("7 image(s) were written") && about().contains("wizard_out") && back());

    wizard.back();
    CHECK(wizard.currentId() == DatasetWizard::OutputPage);
    wizard.m_sources = {{IngestSource::Kind::ImageFolder, images}};
    wizard.next();
    CHECK(QTest::qWaitFor([&] { return !wizard.m_running; }, 20000));
    CHECK(wizard.report().ok && wizard.report().framesWritten > 0 && about() == "The dataset is ready.");
    CHECK(!back() && wizard.button(QWizard::FinishButton)->isEnabled());
}

static void testSafety(PicAnnotate &w, const QString &tmp)
{
    testNewSourceKeepsWork(w, tmp);
    testSaveBesideImages(w, tmp);
    testCopiesAreObjects(w, tmp);
    testWhileTracking(w, tmp);
    testImportOtherImages(w, tmp);
    testPasteIntoOtherProject(w, tmp);
    testWizardAgain(tmp);
}
