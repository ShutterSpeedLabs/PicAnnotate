// Fields of classes, checking what is done, and the windows for finding.
#include "ai/autoannotator.h"
#include "ai/predictioncontroller.h"
#include "io/datasetcheck.h"
#include "io/frameexporter.h"

// Edit Class, and Undo in the menu: the list, the picture, the tools and the star in the title follow.
static void testClassEditWindow(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- a class edited in its window is one step\n");
    makeFolder(tmp + "/class_edit", 2);
    CHECK(openFolder(w, tmp + "/class_edit"));
    LabelSchema &schema = w.project.labelSchema();
    const int cat = schema.addClass("cat", Qt::red);
    schema.addClass("dog", Qt::blue);
    w.labelPanel->refresh();
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(10, 10, 100, 60), cat));
    w.annotations->undoStack()->setClean();
    w.unsavedOutsideUndo = false;
    w.updateWindowModifiedState();
    w.labelPanel->setCurrentLabelId(cat);
    const auto shown = [&w, cat] {
        const QListWidget *list = w.labelPanel->m_listWidget;
        for (int i = 0; i < list->count(); ++i) {
            if (list->item(i)->data(Qt::UserRole).toInt() == cat)
                return list->item(i)->text();
        }
        return QString();
    };
    const auto inDialog = [&w](const std::function<void(ClassEditDialog *)> &act) {
        bool seen = false;
        QTimer t;
        QObject::connect(&t, &QTimer::timeout, &w, [&] {
            if (auto *dialog = qobject_cast<ClassEditDialog *>(QApplication::activeModalWidget()); dialog && !seen) {
                seen = true;
                act(dialog);
            }
        });
        t.start(20);
        w.labelPanel->m_editButton->click();
        return seen;
    };
    const int steps = w.annotations->undoStack()->count();
    CHECK(shown() == "cat" && !w.isWindowModified() && w.ui->actionPolygone->isEnabled());
    CHECK(inDialog([](ClassEditDialog *d) { d->accept(); }) && w.annotations->undoStack()->count() == steps && !w.isWindowModified());
    CHECK(inDialog([](ClassEditDialog *d) {
        d->m_nameEdit->setText("tiger");
        d->m_color = QColor("#35f5c5");
        for (int i = 0; i < d->m_typeChecks.size(); ++i)
            d->m_typeChecks.at(i)->setChecked(i == int(ShapeType::Rect));
        d->accept();
    }));
    CHECK(shown() == "tiger" && schema.findClass(cat)->color == QColor("#35f5c5") && w.annotations->undoStack()->count() == steps + 1);
    CHECK(w.isWindowModified() && w.labelPanel->currentLabelId() == cat && !w.ui->actionPolygone->isEnabled());
    CHECK(w.ui->graphicsView->m_schema.findClass(cat)->name == "tiger");
    auto *undo = w.findChild<QAction *>("actionUndo");
    undo->trigger();
    CHECK(shown() == "cat" && schema.findClass(cat)->color == QColor(Qt::red) && !w.isWindowModified());
    CHECK(w.labelPanel->currentLabelId() == cat && w.ui->actionPolygone->isEnabled());
    CHECK(w.ui->graphicsView->m_schema.findClass(cat)->name == "cat");
    w.annotations->undoStack()->redo();
    CHECK(shown() == "tiger" && w.isWindowModified() && !w.ui->actionPolygone->isEnabled());
    w.annotations->undoStack()->undo();
}

static void testFields(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- fields of a class\n");
    makeFolder(tmp + "/fields", 6);
    CHECK(openFolder(w, tmp + "/fields"));
    w.project.setLabelSchema(LabelSchema());
    LabelSchema &schema = w.project.labelSchema();

    // The kinds of values.
    ClassField colour{"colour", ClassField::Kind::Choice, {"red", "blue"}, false};
    ClassField damaged{"damaged", ClassField::Kind::YesNo, {}, false};
    ClassField wheels{"wheels", ClassField::Kind::Number, {}, false};
    ClassField plate{"plate", ClassField::Kind::Text, {}, false};
    ClassField braking{"braking", ClassField::Kind::YesNo, {}, true};
    CHECK(colour.accepted("RED") == "red" && !colour.accepted("green").isValid());
    CHECK(damaged.accepted("no") == false && damaged.accepted(true) == true && !damaged.accepted("perhaps").isValid());
    CHECK(wheels.accepted("4") == 4.0 && !wheels.accepted("four").isValid() && !wheels.accepted("nan").isValid());
    CHECK(plate.accepted(" AB 1 ") == "AB 1" && !plate.accepted("  ").isValid());
    CHECK(ClassField::isGoodName("colour") && !ClassField::isGoodName(" ") && !ClassField::isGoodName("Confidence"));

    // The class window writes and reads them.
    ClassEditDialog dialog(&schema, ClassEditDialog::Mode::Add, &w);
    dialog.m_nameEdit->setText("car");
    CHECK(dialog.fields().isEmpty() && dialog.m_okButton->isEnabled());
    dialog.findChild<QPushButton *>("addField")->click();
    CHECK(!dialog.m_okButton->isEnabled());   // a field without a name
    dialog.m_fields->m_table->item(0, 0)->setText("colour");
    CHECK(!dialog.m_okButton->isEnabled() && dialog.m_okButton->toolTip().contains("choices"));
    dialog.m_fields->m_table->item(0, 2)->setText("red, blue,, Red");
    CHECK(dialog.m_okButton->isEnabled() && dialog.fields() == QVector<ClassField>{colour});
    dialog.m_fields->addRow(ClassField{"Colour", ClassField::Kind::YesNo, {}, false, {}}, false);
    emit dialog.m_fields->changed();
    dialog.updateOkEnabled();
    CHECK(!dialog.m_okButton->isEnabled());   // twice
    dialog.m_fields->m_table->item(1, 0)->setText("confidence");
    CHECK(!dialog.m_okButton->isEnabled());   // taken
    const QVector<ClassField> all{colour, damaged, wheels, plate, braking};
    dialog.setFields(all);
    CHECK(dialog.fields() == all && dialog.m_okButton->isEnabled());
    CHECK(!(dialog.m_fields->m_table->item(0, 0)->flags() & Qt::ItemIsEditable));

    const int car = schema.addClass("car", Qt::red), person = schema.addClass("person", Qt::blue);
    schema.setClassFields(car, all);
    w.annotations->notifyLabelSchemaChanged();
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(10, 10, 100, 60), car));
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(200, 10, 100, 60), car));
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(300, 200, 50, 90), person));
    QApplication::processEvents();
    CHECK(w.fieldsPanel->isHidden());
    w.ui->graphicsView->selectShapes({0});
    CHECK(!w.fieldsPanel->isHidden() && w.fieldsPanel->m_editors.size() == 5);
    const auto box = [&w](const char *name) { return w.fieldsPanel->findChild<QComboBox *>(QStringLiteral("field_") + name); };
    const auto edit = [&w](const char *name) { return w.fieldsPanel->findChild<QLineEdit *>(QStringLiteral("field_") + name); };
    const auto choose = [&](const char *name, int index) {
        box(name)->setCurrentIndex(index);
        emit box(name)->activated(index);
        QApplication::processEvents();
    };
    const auto write = [&](const char *name, const QString &text) {
        edit(name)->setFocus();
        edit(name)->clear();
        QTest::keyClicks(edit(name), text);
        QTest::keyClick(edit(name), Qt::Key_Return);
        QApplication::processEvents();
    };
    const auto valueOf = [&w](int shape, const char *name) {
        return std::as_const(w.project).annotationsAt(0).shapes().at(shape).attributes().value(name);
    };
    choose("colour", 2);
    choose("damaged", 1);
    write("wheels", "4");
    write("plate", "AB 12");
    CHECK(valueOf(0, "colour") == "blue" && valueOf(0, "damaged") == true && valueOf(0, "wheels") == 4.0 && valueOf(0, "plate") == "AB 12");
    CHECK(w.ui->graphicsView->selectedShapeIndices() == QVector<int>{0});   // still selected
    write("wheels", "many");
    CHECK(valueOf(0, "wheels") == 4.0 && edit("wheels")->text() == "4");
    choose("damaged", 2);
    CHECK(valueOf(0, "damaged") == false);
    choose("damaged", 0);
    CHECK(!valueOf(0, "damaged").isValid());
    // Two of them: what differs is said so, and both change in one step.
    w.ui->graphicsView->selectShapes({0, 1});
    CHECK(box("colour")->currentIndex() == 0 && box("colour")->itemText(0).contains("different"));
    const int steps = w.annotations->undoStack()->count();
    choose("colour", 1);
    CHECK(valueOf(0, "colour") == "red" && valueOf(1, "colour") == "red" && w.annotations->undoStack()->count() == steps + 1);
    w.annotations->undoStack()->undo();
    CHECK(valueOf(0, "colour") == "blue" && !valueOf(1, "colour").isValid());
    w.ui->graphicsView->selectShapes({0, 2});   // of two classes
    CHECK(w.fieldsPanel->isHidden());
    w.ui->graphicsView->selectShapes({2});
    CHECK(w.fieldsPanel->isHidden());
    const LabelClass *label = schema.findClass(car);
    CHECK(label->emptyFields(std::as_const(w.project).annotationsAt(0).shapes().at(0)) == QStringList({"damaged", "braking"}));

    // On a track: said once for all of it, unless it may change.
    AnnoShape moving = AnnoShape::makeRect(QRectF(50, 300, 80, 50), car);
    const int track = w.annotations->startTrack(0, moving, ShapeType::Rect);
    moving.setRect(QRectF(250, 300, 80, 50));
    w.annotations->setTrackKeyframe(track, 4, moving);
    QApplication::processEvents();
    w.onFrameRequested(2);
    CHECK(std::as_const(w.project).resolvedShapes(2).size() == 1);
    w.setShapeField(2, {0}, "colour", "red");
    CHECK(w.project.tracks().track(track)->keyframeCount() == 2);
    CHECK(w.project.tracks().track(track)->shapeAt(0)->attributes().value("colour") == "red"
          && w.project.tracks().track(track)->shapeAt(4)->attributes().value("colour") == "red");
    // The same through the panel, as a user does it: the program crashed there once.
    w.ui->graphicsView->selectShapes({0});
    CHECK(!w.fieldsPanel->isHidden());
    choose("colour", 2);
    CHECK(w.project.tracks().track(track)->shapeAt(4)->attributes().value("colour") == "blue");
    CHECK(w.ui->graphicsView->selectedShapeIndices() == QVector<int>{0} && !w.fieldsPanel->isHidden() && box("colour")->currentIndex() == 2);
    // With the list open and real keys: they go to the list's own window, which must not be
    // deleted while it is still busy with them.
    for (int round = 0; round < 3; ++round) {
        w.ui->graphicsView->selectShapes({0});
        QComboBox *open = box("colour");
        const QString before = open->currentText();
        open->showPopup();
        QApplication::processEvents();
        QWindow *list = open->view()->window()->windowHandle();
        CHECK(list);
        QTest::keyClick(list, before == "blue" ? Qt::Key_Up : Qt::Key_Down);
        QTest::keyClick(list, Qt::Key_Return);
        QTest::qWait(30);
        CHECK(box("colour") && box("colour")->currentText() != before && !box("colour")->currentText().isEmpty());
    }
    write("plate", "T 1");
    CHECK(w.project.tracks().track(track)->shapeAt(0)->attributes().value("plate") == "T 1");
    action(w, "actionReview")->trigger();
    QApplication::processEvents();
    action(w, "actionReview")->trigger();
    w.onFrameRequested(2);
    w.setShapeField(2, {0}, "braking", true);
    CHECK(w.project.tracks().track(track)->keyframeCount() == 3);
    CHECK(!w.project.tracks().track(track)->shapeAt(1)->attributes().contains("braking")
          && w.project.tracks().track(track)->shapeAt(3)->attributes().value("braking") == true);

    // Saved and read again.
    const QString file = tmp + "/fields.pann.json";
    CHECK(w.saveProjectTo(file));
    Project again;
    QString error;
    CHECK(again.load(file, &error));
    CHECK(again.labelSchema().findClassByName("car")->fields == all);
    CHECK(again.annotationsAt(0).shapes().at(0).attributes().value("wheels") == 4.0);

    // A model's word for a class finds the class.
    ClassWords words;
    words.name = "pedestrian";
    words.synonyms = {"walker"};
    schema.setClassWords(person, words);
    CHECK(w.predictionController->resolveLabelId("Pedestrian") == person && w.predictionController->resolveLabelId("walker") == person);
    CHECK(w.phrasesToFind() == QStringList({"car", "pedestrian"}) || !w.predictionPanel->phrases().isEmpty());
}

static void testTypedText(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- what is being typed stays with its image and its shape\n");
    makeFolder(tmp + "/typed", 4);
    CHECK(openFolder(w, tmp + "/typed"));
    w.project.setLabelSchema(LabelSchema());
    const int car = w.project.labelSchema().addClass("car", Qt::red);
    w.project.labelSchema().setClassFields(car, {ClassField{"plate", ClassField::Kind::Text, {}, false, {}}});
    w.annotations->notifyLabelSchemaChanged();
    ImageClassSet classes;
    classes.fields = {ClassField{"place", ClassField::Kind::Text, {}, false, {}}};
    w.onImageClassesEdited(classes, -1, "fields");
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(10, 10, 60, 40), car));
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(90, 10, 60, 40), car));
    const auto stored = [&w](int frame) { return std::as_const(w.project).annotationsAt(frame); };
    FrameAnnotations second = stored(1);
    second.setTags({"night"});
    w.annotations->setFrameAnnotations(1, second, "tags");
    w.onFrameRequested(0);
    // Typed, and the field is not left: the buttons of the toolbar take no focus.
    const auto type = [](QLineEdit *edit, const QString &text) {
        CHECK(edit);
        if (edit) {
            edit->setText(text);
            edit->setModified(true);
        }
    };
    auto *tags = w.imageClassPanel->findChild<QLineEdit *>("imageTags");
    type(tags, "rain");
    w.annotations->addShape(0, AnnoShape::makeRect(QRectF(10, 90, 60, 40), car));   // the same image is shown again
    CHECK(tags->text() == "rain" && stored(0).tags().isEmpty());
    w.on_actionNext_Frame_triggered();
    CHECK(w.project.currentIndex() == 1 && stored(0).tags() == QStringList{"rain"});
    CHECK(stored(1).tags() == QStringList{"night"} && tags->text() == "night");
    auto *place = w.imageClassPanel->findChild<QLineEdit *>("field_place");
    type(place, "bridge");
    w.on_actionPrevious_Frame_triggered();
    CHECK(w.project.currentIndex() == 0 && stored(1).fields().value("place") == "bridge" && !stored(0).fields().contains("place"));

    // A field of a shape, then another image, or another shape.
    const auto plateOf = [&stored](int shape) { return stored(0).shapes().at(shape).attributes().value("plate"); };
    const auto plate = [&w] { return w.fieldsPanel->findChild<QLineEdit *>("field_plate"); };
    w.ui->graphicsView->selectShapes({0});
    type(plate(), "AB 1");
    w.on_actionNext_Frame_triggered();
    CHECK(plateOf(0) == "AB 1" && !plateOf(1).isValid());
    w.onFrameRequested(0);
    w.ui->graphicsView->selectShapes({0});
    type(plate(), "AB 2");
    w.ui->graphicsView->selectShapes({1});
    CHECK(plate()->text().isEmpty());
    QApplication::processEvents();
    CHECK(plateOf(0) == "AB 2" && !plateOf(1).isValid() && w.ui->graphicsView->selectedShapeIndices() == QVector<int>{1});

    // What is half drawn stays on its image as well: not after another one, but after an edit.
    AnnotationGraphicsView *view = w.ui->graphicsView;
    view->setDrawMode(AnnotationGraphicsView::DrawMode::Polygon);
    QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, view->mapFromScene(QPointF(30, 30)));
    w.displayCurrentFrame();
    CHECK(view->cancelDrawing());
    QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, view->mapFromScene(QPointF(30, 30)));
    w.on_actionNext_Frame_triggered();
    CHECK(!view->cancelDrawing());
    view->setDrawMode(AnnotationGraphicsView::DrawMode::None);
    w.onFrameRequested(0);
    view->selectShapes({1});

    // Saving counts it as well, and it does not go into another project.
    type(tags, "fog");
    type(plate(), "CD 3");
    CHECK(w.saveProjectTo(tmp + "/typed.json") && stored(0).tags() == QStringList{"fog"} && plateOf(1) == "CD 3");
    CHECK(!w.hasUnsavedChanges());
    type(tags, "snow");
    CHECK(openFolder(w, tmp + "/typed") && stored(0).tags() != QStringList{"snow"});
}

static void testReview(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- review\n");
    makeFolder(tmp + "/review", 6);
    CHECK(openFolder(w, tmp + "/review"));
    w.project.setLabelSchema(LabelSchema());   // classes stay when another folder is opened
    w.annotations->notifyLabelSchemaChanged();
    const int thing = w.project.labelSchema().addClass("thing", Qt::red);
    for (int f = 0; f < 4; ++f)
        w.annotations->addShape(f, AnnoShape::makeRect(QRectF(10, 10, 50, 50), thing));
    // Nobody marks images done: all with something on them wait, those with only a track too.
    CHECK(!FrameSearch::hasDoneFrames(w.project) && FrameSearch::waitingForReview(w.project, false) == QVector<int>({0, 1, 2, 3}));
    const int follows = w.project.tracks().createTrack(thing, ShapeType::Rect);
    w.project.tracks().track(follows)->setKeyframe(3, AnnoShape::makeRect(QRectF(90, 90, 30, 30), thing));
    w.project.tracks().track(follows)->setKeyframe(5, AnnoShape::makeRect(QRectF(95, 90, 30, 30), thing));
    CHECK(FrameSearch::waitingForReview(w.project, false) == QVector<int>({0, 1, 2, 3, 4, 5}));
    w.onFrameRequested(0);
    action(w, "actionReview")->trigger();
    CHECK(w.reviewBar->m_text->text().contains("6 to check") && w.reviewBar->m_text->text().startsWith("Is it right?"));
    w.reviewBar->m_checked->click();
    // The first one that is checked does not end the review of the others.
    CHECK(w.project.currentIndex() == 1 && w.reviewBar->m_text->text().contains("5 to check, 0 to fix, 1 checked"));
    w.reviewBar->m_close->click();
    w.project.tracks().removeTrack(follows);
    w.annotations->undoStack()->undo();
    CHECK(std::as_const(w.project).annotationsAt(0).status() != ReviewStatus::Checked);
    for (int f : {1, 2, 3}) {
        w.onFrameRequested(f);
        action(w, "actionMark_Frame_Done")->trigger();
    }
    CHECK(FrameSearch::hasDoneFrames(w.project) && FrameSearch::waitingForReview(w.project, true) == QVector<int>({1, 2, 3}));
    w.onFrameRequested(0);
    CHECK(w.reviewBar->isHidden());
    action(w, "actionReview")->trigger();
    CHECK(!w.reviewBar->isHidden() && w.project.currentIndex() == 1);   // it goes to the first that waits
    CHECK(w.reviewBar->m_text->text().contains("3 to check"));
    const int height = w.ui->graphicsView->height();
    CHECK(height > 200);

    w.reviewBar->m_checked->click();
    CHECK(std::as_const(w.project).annotationsAt(1).status() == ReviewStatus::Checked && w.project.currentIndex() == 2);
    CHECK(std::as_const(w.project).annotationsAt(1).boxesComplete());
    // What is wrong is asked for in a window.
    QTimer::singleShot(100, &w, [] {
        if (auto *box = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
            box->setTextValue("  the bus is missing ");
            box->accept();
        }
    });
    w.reviewBar->m_needsFix->click();
    CHECK(std::as_const(w.project).annotationsAt(2).status() == ReviewStatus::NeedsFix);
    CHECK(std::as_const(w.project).annotationsAt(2).reviewNote() == "the bus is missing" && w.project.currentIndex() == 3);
    CHECK(w.reviewBar->m_text->text().contains("1 to check, 1 to fix, 1 checked"));
    w.reviewBar->m_close->click();
    CHECK(w.reviewBar->isHidden() && !action(w, "actionReview")->isChecked());
    // Whoever fixes it goes there and sees the note, outside of a review too.
    action(w, "actionNext_To_Fix")->trigger();
    CHECK(w.project.currentIndex() == 2 && !w.reviewBar->isHidden() && w.reviewBar->m_text->text().contains("the bus is missing"));
    CHECK(w.reviewBar->m_checked->isHidden() && !w.reviewBar->m_fixed->isHidden());

    // The frame list tells and filters.
    FrameListModel *model = w.framePanel->model();
    CHECK(model->statusOf(1) == FrameListModel::Status::Checked && model->statusOf(2) == FrameListModel::Status::NeedsFix);
    CHECK(model->data(model->index(2), Qt::ToolTipRole).toString().contains("the bus is missing"));
    const auto shown = [&w](FrameFilterProxy::StatusFilter filter) {
        w.framePanel->m_statusFilter->setCurrentIndex(w.framePanel->m_statusFilter->findData(int(filter)));
        QApplication::processEvents();
        return w.framePanel->m_proxy->rowCount();
    };
    CHECK(shown(FrameFilterProxy::StatusFilter::NeedsFix) == 1 && shown(FrameFilterProxy::StatusFilter::Checked) == 1);
    CHECK(shown(FrameFilterProxy::StatusFilter::NotChecked) == 1 && shown(FrameFilterProxy::StatusFilter::Done) == 2);
    CHECK(shown(FrameFilterProxy::StatusFilter::All) == 6);

    // Exports leave out what needs fixing, or all that is not checked.
    ExportOptions options;
    CHECK(FrameExporter::framesToExport(w.project, options) == QList<int>({0, 1, 3}));
    options.leaveOutNeedsFix = false;
    CHECK(FrameExporter::framesToExport(w.project, options) == QList<int>({0, 1, 2, 3}));
    options.onlyChecked = true;
    CHECK(FrameExporter::framesToExport(w.project, options) == QList<int>({1}));
    ExportDatasetDialog exporting(false, &w);
    CHECK(exporting.m_onlyChecked->isHidden());
    exporting.setProject(w.project);
    CHECK(!exporting.m_onlyChecked->isHidden() && !exporting.m_leaveOutNeedsFix->isHidden());
    CHECK(exporting.options().leaveOutNeedsFix && !exporting.options().onlyChecked);
    const DatasetCheck::Result result = w.runDatasetCheck(DatasetCheck::Options());
    bool told = false;
    for (const auto &finding : result.findings)
        told = told || (finding.id == "needs_fixing" && finding.frames == QList<int>{2});
    CHECK(told);
    for (const auto &finding : result.findings)
        CHECK(finding.id != "untouched_images" || !finding.frames.contains(2));

    const QString file = tmp + "/review.pann.json";
    CHECK(w.saveProjectTo(file));
    Project again;
    QString error;
    CHECK(again.load(file, &error));
    CHECK(again.annotationsAt(2).status() == ReviewStatus::NeedsFix && again.annotationsAt(2).reviewNote() == "the bus is missing");
    CHECK(again.annotationsAt(1).status() == ReviewStatus::Checked);

    w.reviewBar->m_fixed->click();
    CHECK(std::as_const(w.project).annotationsAt(2).status() == ReviewStatus::Completed && w.reviewBar->isHidden());
    w.annotations->undoStack()->undo();
    CHECK(std::as_const(w.project).annotationsAt(2).status() == ReviewStatus::NeedsFix && !w.reviewBar->isHidden());
}

static void testFindingWindows(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- windows for finding by text, outlines and tracks\n");
    PredictionPanel *panel = w.predictionPanel;
    action(w, "actionFind_By_Text")->trigger();
    QApplication::processEvents();
    CHECK(panel->selectedTask() == ModelTask::TextDetection && !panel->m_phrases->isHidden() && w.predictionDock->isVisible());
    CHECK(w.autoAnnotator->task() == ModelTask::TextDetection);
    panel->m_phrases->setText("forklift, Forklift; yellow helmet");
    CHECK(w.phrasesToFind() == QStringList({"forklift", "yellow helmet"}));
    panel->m_phrases->clear();
    CHECK(w.phrasesToFind() == QStringList({"thing"}));
    panel->m_outlines->setChecked(true);
    CHECK(panel->wantsOutlines());
    panel->m_taskCombo->setCurrentIndex(panel->m_taskCombo->findData(int(ModelTask::Segmentation)));
    CHECK(panel->m_phrases->isHidden() && panel->m_outlines->isHidden() && !panel->wantsOutlines());
    panel->m_taskCombo->setCurrentIndex(0);
    panel->m_outlines->setChecked(false);
    CHECK(panel->selectedTask() == ModelTask::Detection && !panel->wantsOutlines());

    // Which boxes become outlines.
    w.onFrameRequested(0);
    const QString id = std::as_const(w.project).annotationsAt(0).shapes().at(0).id();
    OutlineDialog all(w.project, {}, &w);
    CHECK(all.m_theSelected->isHidden() && all.m_start->isEnabled() && all.selection().frames == QList<int>{0});
    CHECK(all.m_allImages->text().contains("4 boxes on 4"));
    all.m_allImages->setChecked(true);
    CHECK(all.selection().frames.size() >= 4 && all.selection().ids.isEmpty());
    OutlineDialog one(w.project, {id}, &w);
    CHECK(one.selection().ids == QStringList{id} && !one.m_class->isEnabled());
    w.onFrameRequested(5);
    OutlineDialog elsewhere(w.project, {}, &w);   // nothing on this image
    CHECK(elsewhere.m_allImages->isChecked() && elsewhere.m_start->isEnabled());

    // How tracks are looked for.
    QSettings().remove("tracks/find");
    w.project.labelSchema().addClass("Car", Qt::green);
    FindTracksDialog tracks(w.project, &w);
    CHECK(tracks.m_byDetector->isChecked() && tracks.settings().onlyClasses == QStringList{"Car"});   // "thing" it does not know
    CHECK(tracks.settings().from == 0 && tracks.settings().to == 5 && tracks.m_start->isEnabled());
    CHECK(tracks.m_note->text().contains("6 frames") && tracks.m_note->text().contains("not a video"));
    tracks.m_byText->setChecked(true);
    tracks.m_phrases->clear();
    CHECK(!tracks.m_start->isEnabled());
    tracks.m_phrases->setText("dog, cat");
    CHECK(tracks.m_start->isEnabled() && tracks.settings().phrases == QStringList({"dog", "cat"}) && tracks.settings().task == ModelTask::TextDetection);
    CHECK(tracks.settings().score < 0.4f);
    tracks.m_from->setValue(6);
    CHECK(!tracks.m_start->isEnabled());

    // The Model Manager goes where a model is missing.
    ModelManagerDialog models(&w);
    models.showTask(ModelTask::TextDetection);
    CHECK(models.currentSpec() && models.currentSpec()->task == ModelTask::TextDetection);
    CHECK(ModelManager::instance().toDownload("sam2.1-large-encoder").size() == 2 || ModelManager::instance().isUsable("sam2.1-large-encoder"));
    CHECK(ModelManager::instance().toDownload("yolov8n").isEmpty());
    Q_UNUSED(tmp);
}

// A red ball on a table that rolls to the right, one picture after another.
static void rollingBall(const QString &dir, int count)
{
    QDir().mkpath(dir);
    for (int i = 0; i < count; ++i) {
        QImage image(900, 600, QImage::Format_RGB32);
        image.fill(QColor(190, 170, 150));
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.fillRect(0, 380, 900, 220, QColor(140, 100, 70));
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(200, 30, 40));
        painter.drawEllipse(QPointF(200 + 14 * i, 340), 90, 90);
        painter.setBrush(QColor(240, 140, 150));
        painter.drawEllipse(QPointF(170 + 14 * i, 305), 18, 18);
        painter.end();
        image.save(QStringLiteral("%1/ball%2.png").arg(dir).arg(i, 2, 10, QLatin1Char('0')));
    }
}

// What an agent does with all of it. The parts whose models are not there are left out.
static void testAgentFinds(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- agent tools for fields, review, finding, outlines and tracks\n");
    rollingBall(tmp + "/ball", 8);
    CHECK(openFolder(w, tmp + "/ball"));
    w.project.setLabelSchema(LabelSchema());
    McpAccess::setAllowedFolders({tmp});
    McpHost host(&w, false);
    int id = 0;
    const auto call = [&](const QString &tool, const QJsonObject &args) {
        QJsonObject out;
        bool answered = false;
        host.server()->handle({{"jsonrpc", "2.0"}, {"id", ++id}, {"method", "tools/call"}, {"params", QJsonObject{{"name", tool}, {"arguments", args}}}},
                              nullptr, [&](const McpServer::Reply &reply) { out = reply.message["result"].toObject(); answered = true; });
        CHECK(QTest::qWaitFor([&answered] { return answered; }, 60000));
        return out;
    };
    // Long work answers with a job; its result comes later.
    const auto finished = [&](QJsonObject reply) {
        for (int i = 0; i < 20 && reply["structuredContent"].toObject().contains("job_id")
                        && !reply["structuredContent"].toObject().contains("result") && !reply["isError"].toBool(); ++i) {
            const QJsonObject content = reply["structuredContent"].toObject();
            if (content.contains("state") && content["state"] != "running")
                break;
            reply = call("job_status", {{"job_id", content["job_id"]}, {"wait_seconds", 20}});
        }
        return reply;
    };
    host.server()->handle({{"jsonrpc", "2.0"}, {"id", 0}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-11-25"}, {"clientInfo", QJsonObject{{"name", "robot"}}}}}},
                          nullptr, [](const McpServer::Reply &) {});
    const auto data = [](const QJsonObject &r) { return r["structuredContent"].toObject(); };
    const auto refused = [](const QJsonObject &r) { return r["isError"].toBool(); };
    const auto text = [](const QJsonObject &r) { return QString::fromUtf8(QJsonDocument(r).toJson(QJsonDocument::Compact)); };

    // Fields.
    const QJsonArray fields{QJsonObject{{"name", "colour"}, {"choices", QJsonArray{"red", "blue"}}}, QJsonObject{{"name", "rolls"}, {"kind", "yes_no"}}};
    QJsonObject r = call("add_class", {{"name", "ball"}, {"fields", fields}});
    CHECK(!refused(r) && text(r).contains("colour") && w.project.labelSchema().findClassByName("ball")->fields.size() == 2);
    CHECK(refused(call("edit_class", {{"name", "ball"}, {"fields", QJsonArray{QJsonObject{{"name", "confidence"}, {"kind", "text"}}}}})));
    CHECK(refused(call("edit_class", {{"name", "ball"}, {"fields", QJsonArray{QJsonObject{{"name", "size"}, {"choices", QJsonArray{"one"}}}}}})));
    CHECK(w.project.labelSchema().findClassByName("ball")->fields.size() == 2);
    r = data(call("add_shapes", {{"frame", 1}, {"shapes", QJsonArray{QJsonObject{{"class", "ball"}, {"box", QJsonArray{110, 250, 180, 180}}, {"attributes", QJsonObject{{"colour", "Red"}}}}}}}));
    const QString ball = r["ids"][0].toString();
    CHECK(!ball.isEmpty() && std::as_const(w.project).annotationsAt(0).shapes().at(0).attributes().value("colour") == "red");
    r = call("edit_shapes", {{"frame", 1}, {"shapes", QJsonArray{QJsonObject{{"id", ball}, {"attributes", QJsonObject{{"colour", "green"}}}}}}});
    CHECK(refused(r) && text(r).contains("red, blue"));
    r = data(call("edit_shapes", {{"frame", 1}, {"shapes", QJsonArray{QJsonObject{{"id", ball}, {"attributes", QJsonObject{{"rolls", "yes"}, {"colour", QJsonValue::Null}}}}}}}));
    CHECK(r["shapes"][0]["attributes"]["rolls"] == true && !r["shapes"][0]["attributes"].toObject().contains("colour"));

    // A changed class is a step of its own; a refused change is none.
    const int steps = w.annotations->undoStack()->count();
    CHECK(refused(call("edit_class", {{"name", "ball"}, {"color", "#123456"}, {"new_name", " "}})) && w.annotations->undoStack()->count() == steps);
    CHECK(!refused(call("edit_class", {{"name", "ball"}, {"new_name", "globe"}, {"color", "#123456"}, {"training_name", "round thing"}})));
    CHECK(w.project.labelSchema().findClassByName("globe") && w.annotations->undoStack()->count() == steps + 1);
    call("undo", {});
    CHECK(!w.project.labelSchema().findClassByName("globe") && w.project.labelSchema().findClassByName("ball")
          && w.project.labelSchema().findClassByName("ball")->color != QColor("#123456") && w.project.labelSchema().findClassByName("ball")->words.isEmpty());

    // Review.
    CHECK(!refused(call("set_frame_status", {{"frames", QJsonArray{1}}, {"status", "needs_fix"}, {"note", "the shadow is not the ball"}})));
    r = data(call("list_frames", {{"status", "needs_fix"}}));
    CHECK(r["frames"].toArray().size() == 1 && text(r).contains("the shadow is not the ball"));
    CHECK(!refused(call("set_frame_status", {{"frames", QJsonArray{1}}, {"status", "checked"}})));
    CHECK(std::as_const(w.project).annotationsAt(0).reviewNote().isEmpty() && std::as_const(w.project).annotationsAt(0).boxesComplete());

    CHECK(refused(call("boxes_to_outlines", {{"class", "elephant"}})) && refused(call("find_tracks", {{"first_frame", 3}, {"last_frame", 3}})));
    ModelManager &models = ModelManager::instance();
    if (!models.isUsable("dfine-s") || !models.isUsable("sam2.1-tiny-encoder")) {
        std::printf("   left out: D-FINE S or SAM 2.1 is not here\n");
        return;
    }
    CHECK(!refused(call("manage_model", {{"action", "select"}, {"model_id", "dfine-s"}})));
    CHECK(!refused(call("manage_model", {{"action", "select"}, {"model_id", "sam2.1-tiny-encoder"}})));
    CHECK(models.selectedModelId(ModelTask::SamDecoder) == "sam2.1-tiny-decoder");   // its other half
    const auto shapeNow = [&w] { return std::as_const(w.project).annotationsAt(0).shapes().value(0); };
    r = finished(call("boxes_to_outlines", {{"frames", QJsonArray{1}}, {"wait_seconds", 40}}));
    CHECK(text(r).contains("\"boxes_outlined\":1") && shapeNow().type() == ShapeType::Polygon && shapeNow().id() == ball);
    CHECK(shapeNow().attributes().value("rolls") == true && !w.runsForAgent && !w.runInProgress && !w.runProgress);
    call("undo", {});
    CHECK(shapeNow().type() == ShapeType::Rect);

    r = finished(call("find_tracks", {{"min_score", 0.35}, {"wait_seconds", 40}}));
    const TrackTimeline &tracks = std::as_const(w.project).tracks();
    CHECK(!refused(r) && tracks.trackCount() >= 1 && !w.runInProgress);
    std::printf("   %s\n", qPrintable(text(data(r)).left(300)));
    r = call("export_dataset", {{"format", "mot"}, {"output_folder", tmp + "/ball_mot"}, {"wait_seconds", 30}});
    CHECK(!refused(r) && QFile::exists(tmp + "/ball_mot/ball/gt/gt.txt") && QFile::exists(tmp + "/ball_mot/ball/img1/000008.png"));

    // Boxes by a detector, outlined by SAM, from the panel this time.
    PredictionPanel *panel = w.predictionPanel;
    panel->m_taskCombo->setCurrentIndex(0);
    panel->m_outlines->setChecked(true);
    w.onFrameRequested(4);
    w.autoAnnotator->detectorOptions().confidenceThreshold = 0.3f;
    QSignalSpy over(w.autoAnnotator, &AutoAnnotator::finished);
    emit panel->runOnFrameRequested();
    CHECK(over.wait(60000) || !over.isEmpty());
    const QVector<Prediction> found = w.predictionStore->allPredictions(4);
    CHECK(std::any_of(found.cbegin(), found.cend(), [](const Prediction &p) { return p.hasPolygon(); }));
    panel->m_outlines->setChecked(false);

    if (!models.isUsable("grounding-dino-tiny-int8")) {
        std::printf("   left out: Grounding DINO is not here\n");
        return;
    }
    CHECK(refused(call("run_detection", {{"find", QJsonArray{" , "}}})));
    r = finished(call("run_detection", {{"frames", QJsonArray{8}}, {"find", QJsonArray{"giraffe", "red ball"}}, {"min_score", 0.4}, {"accept", true}, {"wait_seconds", 50}}));
    CHECK(!refused(r));
    QStringList names;
    for (const AnnoShape &shape : std::as_const(w.project).annotationsAt(7).shapes())
        names << w.project.labelSchema().findClass(shape.labelId())->name;
    std::printf("   found by text: %s\n", qPrintable(names.join(", ")));
    CHECK(names.contains("red ball") && !names.contains("giraffe"));
}
