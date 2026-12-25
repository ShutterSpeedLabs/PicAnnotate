// Panels and dialogs that keep something longer than they should, or lose it.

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

static void testPanels(PicAnnotate &w, const QString &tmp)
{
    testHiddenClassOfAnotherProject(w, tmp);
}
