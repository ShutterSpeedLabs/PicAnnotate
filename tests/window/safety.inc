// Work that another command could throw away, or write into the wrong project.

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

static void testSafety(PicAnnotate &w, const QString &tmp)
{
    testNewSourceKeepsWork(w, tmp);
}
