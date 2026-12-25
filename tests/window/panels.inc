// Panels and dialogs that keep something longer than they should, or lose it.
#include <QProgressDialog>
#define private public
#include "ui/mergedialog.h"
#include "ui/versionsdialog.h"
#undef private

// A class that was hidden in one project is seen again in the next one.
static void testHiddenClassOfAnotherProject(PicAnnotate &w, const QString &tmp)
{
    std::printf("-- a hidden class and another project\n");
    makeFolder(tmp + "/hidden-one", 2);
    makeFolder(tmp + "/hidden-two", 2);
    CHECK(openFolder(w, tmp + "/hidden-one"));
    w.project.setLabelSchema(LabelSchema());
    const int car = w.project.labelSchema().addClass("car", Qt::red);
    w.labelPanel->refresh();
    QListWidget *list = w.labelPanel->findChild<QListWidget *>();
    CHECK(list && list->count() == 1);
    list->item(0)->setCheckState(Qt::Unchecked);
    CHECK(w.labelPanel->hiddenClassIds() == QSet<int>{car});
    w.labelPanel->refresh();
    CHECK(w.labelPanel->hiddenClassIds() == QSet<int>{car});            // the same project: it stays hidden
    CHECK(openFolder(w, tmp + "/hidden-two"));
    CHECK(w.labelPanel->hiddenClassIds().isEmpty());
    for (int i = 0; i < list->count(); ++i)
        CHECK(list->item(i)->checkState() == Qt::Checked);
}

// Work behind a progress window: nothing can be changed under it, and Cancel waits for its end.
static void testWorkBehindProgress(const QString &tmp)
{
    std::printf("-- progress windows\n");
    QWidget window;
    auto *button = new QPushButton("Change", &window);
    auto *change = new QAction("Change", &window);
    change->setShortcut(Qt::Key_F6);
    window.addAction(change);
    int changed = 0;
    QObject::connect(button, &QPushButton::clicked, &window, [&changed] { ++changed; });
    QObject::connect(change, &QAction::triggered, &window, [&changed] { ++changed; });
    window.show();
    CHECK(QTest::qWaitForWindowExposed(&window));
    // At once, before there is anything of the progress to be seen.
    std::atomic<bool> tried{false};
    QTimer::singleShot(0, &window, [&] {
        QTest::mouseClick(button, Qt::LeftButton);
        QShortcutEvent key(QKeySequence(Qt::Key_F6), 0);
        QCoreApplication::sendEvent(change, &key);
        tried = true;
    });
    ProgressRunner::run(&window, "Work", "%1 of %2", [&](const ProgressRunner::Progress &) {
        for (int i = 0; i < 2000 && !tried; ++i) QThread::msleep(5);
    });
    CHECK(tried && changed == 0);
    QTest::mouseClick(button, Qt::LeftButton);
    CHECK(changed == 1);                                                  // and afterwards it works

    // Cancel, and closing the window of the progress: it stays until the work has ended.
    std::atomic<bool> stopped{false}, mayEnd{false};
    int looks = 0;
    bool stayed = true, said = true;
    QTimer watch;
    watch.setInterval(20);
    QObject::connect(&watch, &QTimer::timeout, &window, [&] {
        auto *dialog = qobject_cast<QProgressDialog *>(QApplication::activeModalWidget());
        if (looks == 0) {
            if (!dialog)
                return;
            QTest::mouseClick(dialog->findChild<QPushButton *>(), Qt::LeftButton);
            dialog->close();
        }
        stayed = stayed && dialog && dialog->isVisible();
        said = said && dialog && dialog->findChild<QLabel *>()->text() == "Stopping...";
        if (++looks >= 15 && stopped)                                     // longer than the bar needs to move again
            mayEnd = true;
    });
    watch.start();
    ProgressRunner::run(&window, "Work", "%1 of %2", [&](const ProgressRunner::Progress &progress) {
        for (int i = 0; i < 2000 && progress(1, 10); ++i) QThread::msleep(5);
        stopped = !progress(2, 10);
        for (int i = 0; i < 2000 && !mayEnd; ++i) QThread::msleep(5);
    });
    watch.stop();
    CHECK(stopped && looks >= 15 && stayed && said);

    // Merge: a dataset whose reading was cancelled is not added.
    Project project;
    QString error;
    makeFolder(tmp + "/merge-cancel", 2);
    CHECK(project.openFolder(tmp + "/merge-cancel", &error) && project.save(tmp + "/merge-cancel.json", &error));
    MergeDialog merge;
    bool pressed = false;
    QTimer::singleShot(0, &merge, [&pressed] {
        for (QWidget *one : QApplication::topLevelWidgets()) {
            if (auto *dialog = qobject_cast<QProgressDialog *>(one)) {
                pressed = true;
                emit dialog->canceled();
            }
        }
    });
    const bool added = merge.addSource(tmp + "/merge-cancel.json");       // may be over before it could be cancelled
    CHECK(added == !pressed && merge.m_sources.size() == (pressed ? 0 : 1));
}

// A folder that cannot be merged into is refused while the dialog and all in it are still there.
static void testMergeIntoFullFolder(const QString &tmp)
{
    std::printf("-- merge: a folder that is not empty\n");
    makeFolder(tmp + "/merge-full", 1);
    MergeDialog merge;
    for (const char *name : {"one", "two"}) {
        DatasetMerge::Source source;
        source.path = tmp + '/' + name + ".json";
        source.name = name;
        source.classes = QStringList{"car"};
        merge.m_sources.append(source);
    }
    merge.fill();
    merge.setFolder(tmp + "/merge-full");
    CHECK(merge.m_merge->isEnabled());
    merge.m_classes->item(1, 2)->setText("vehicle");
    merge.m_merge->click();
    CHECK(merge.result() != QDialog::Accepted && merge.m_note->text().contains("not empty") && merge.m_sources.size() == 2);
    merge.setFolder(tmp + "/merge-new");
    CHECK(merge.m_note->text().isEmpty() && merge.m_classes->item(1, 2)->text() == "vehicle");
    merge.m_merge->click();
    CHECK(merge.result() == QDialog::Accepted && merge.sources().at(1).rename.value("car") == "vehicle");
}

// The note below the versions is that of the chosen one.
static void testVersionNotes()
{
    std::printf("-- versions: their notes\n");
    VersionsDialog dialog;
    ProjectVersion with, without;
    with.id = "1";
    with.note = "before the change";
    without.id = "2";
    dialog.m_versions = {with, without};
    dialog.m_table->setRowCount(2);
    for (int row = 0; row < 2; ++row)
        dialog.m_table->setItem(row, 0, new QTableWidgetItem(dialog.m_versions.at(row).id));
    dialog.m_table->selectRow(0);
    CHECK(dialog.m_note->text() == "before the change" && dialog.m_restore->isEnabled());
    dialog.m_table->selectRow(1);
    CHECK(dialog.m_note->text().isEmpty() && dialog.m_restore->isEnabled());
}

static void testPanels(PicAnnotate &w, const QString &tmp)
{
    testMergeIntoFullFolder(tmp);
    testVersionNotes();
    testWorkBehindProgress(tmp);
    testHiddenClassOfAnotherProject(w, tmp);
}
