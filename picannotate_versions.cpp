// The main window's commands around versions of a project, the history of each image, and
// merging datasets.
#include "picannotate.h"
#include "ui_picannotate.h"

#include "core/annotationcontroller.h"
#include "core/edithistory.h"
#include "io/datasetmerge.h"
#include "io/projectversions.h"
#include "ui/layoutsdialog.h"
#include "ui/historydialog.h"
#include "ui/labelpanel.h"
#include "ui/mergedialog.h"
#include "ui/progressrunner.h"
#include "ui/publicdatasetsdialog.h"
#include "ui/recentpaths.h"
#include "ui/versionsdialog.h"
#include "remote/remotedisk.h"

#include <QDir>
#include <QFileInfo>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QStatusBar>

void PicAnnotate::setupVersionCommands()
{
    editHistory = new EditHistory(&project, annotations, this);
    const auto command = [this](const QString &text, const char *name, const QString &tip, auto handler) {
        auto *action = new QAction(text, this);
        action->setObjectName(QString::fromLatin1(name));
        action->setToolTip(tip);
        connect(action, &QAction::triggered, this, handler);
        return action;
    };
    menuDataset->insertAction(leaveOutAction, command(tr("Versions..."), "actionVersions", tr("Keep the labels as they are under a name, compare them with later ones, and go back"),
                                                      [this] { openVersions(); }));
    menuDataset->insertAction(leaveOutAction, command(tr("Merge Datasets..."), "actionMerge_Datasets", tr("Make one dataset of several, with one list of classes"),
                                                      [this] { mergeDatasets(); }));
    menuDataset->insertAction(leaveOutAction, command(tr("Configurations..."), "actionDataset_Configurations",
                                                      tr("How folders are read that do not say it themselves: what their classes are called, and which images are meant"),
                                                      [this] { LayoutsDialog(this).exec(); }));
    menuDataset->insertSeparator(leaveOutAction);
    ui->menuFile->insertAction(ui->menuFile->actions().value(int(ui->menuFile->actions().indexOf(ui->actionOpen_Folder)) + 1),
                               command(tr("Get a Public Dataset..."), "actionPublic_Datasets", tr("COCO, Open Images and others: choose classes and how many images"), [this] {
                                   PublicDatasetsDialog dialog(this);
                                   if (dialog.exec() == QDialog::Accepted && confirmDiscardChanges())
                                       openFolderPath(dialog.folder());
                               }));
    ui->menuEdit->addAction(command(tr("History of This Image..."), "actionImage_History", tr("Every change of this image, and any earlier state back again"),
                                    [this] { showImageHistory(); }));
}

void PicAnnotate::showImageHistory()
{
    if (project.currentIndex() < 0 || !project.hasSource())
        return;
    if (!historyDialog) {
        historyDialog = new HistoryDialog(project, *editHistory, this);
        historyDialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(historyDialog, &HistoryDialog::restoreRequested, this, [this](int frame, const FrameAnnotations &state, const QDateTime &) {
            restoreFrame(frame, state);
        });
    }
    historyDialog->showFrame(project.currentIndex());
    historyDialog->show();
    historyDialog->raise();
}

bool PicAnnotate::restoreFrame(int frame, const FrameAnnotations &state)
{
    // A class may have been deleted since: its objects cannot come back without it.
    FrameAnnotations wanted = state;
    int lost = 0;
    for (int i = int(wanted.shapes().size()) - 1; i >= 0; --i) {
        const int label = wanted.shapes().at(i).labelId();
        if (label >= 0 && !std::as_const(project).labelSchema().findClass(label)) {
            wanted.removeShapeAt(i);
            ++lost;
        }
    }
    const EditHistory::Difference what = EditHistory::difference(std::as_const(project).annotationsAt(frame), wanted);
    if (what.isEmpty()) {
        statusBar()->showMessage(tr("The image is labelled like this already."), 5000);
        return false;
    }
    annotations->setFrameAnnotations(frame, wanted, tr("Bring back an earlier state"));
    statusBar()->showMessage(lost > 0 ? tr("Brought back, without %n object(s) whose class is no longer there.", nullptr, lost) : tr("Brought back. Undo takes it away again."), 8000);
    return true;
}

// ---- versions ---------------------------------------------------------------------------------

bool PicAnnotate::saveVersion(const QString &name, const QString &note, QString *error)
{
    const std::shared_ptr<void> still = holdProjectStill();
    bool ok = false;
    ProgressRunner::run(this, tr("Save a Version"), tr("Looking at image %1 of %2"), [&](const ProgressRunner::Progress &progress) {
        ok = ProjectVersions::save(project, currentProjectPath, name, note, nullptr, error, progress);
    });
    return ok;
}

bool PicAnnotate::goBackToVersion(const QString &id, QString *error)
{
    Project then;
    if (!ProjectVersions::open(currentProjectPath, id, project, &then, error))
        return false;
    // As one step that can be undone: labels, tracks, classes and wordings.
    const ProjectAnnotationState before = project.annotationState();
    const ProjectAnnotationState after = then.annotationState();
    project.restoreAnnotationState(after);
    annotations->recordProjectStateChange(before, after, tr("Go back to a version"));
    annotations->notifyLabelSchemaChanged();
    annotations->notifyTracksChanged();
    refreshImageClassPanel();
    labelPanel->refresh();
    displayCurrentFrame();
    return true;
}

void PicAnnotate::openVersions()
{
    if (!project.hasSource()) {
        QMessageBox::information(this, tr("Versions"), tr("Open a project first."));
        return;
    }
    if (currentProjectPath.isEmpty()) {
        if (QMessageBox::question(this, tr("Versions"), tr("Versions lie beside the project's file, and this project has not been saved yet. Save it now?")) != QMessageBox::Yes
            || !promptForPathAndSave())
            return;
    }
    if (!versionsDialog) {
        versionsDialog = new VersionsDialog(this);
        versionsDialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(versionsDialog, &VersionsDialog::saveRequested, this, [this] {
            bool ok = false;
            const QString name = QInputDialog::getText(versionsDialog, tr("Save a Version"), tr("Name, such as \"trained on 24 December\":"), QLineEdit::Normal, QString(), &ok).simplified();
            if (!ok || name.isEmpty())
                return;
            QString error;
            const bool saved = saveVersion(name, QString(), &error);
            versionsDialog->setProjectFile(currentProjectPath);
            versionsDialog->setNote(saved ? tr("Saved.") : error);
        });
        connect(versionsDialog, &VersionsDialog::compareRequested, this, [this](const ProjectVersion &version) {
            Project then;
            QString error;
            if (!ProjectVersions::open(currentProjectPath, version.id, project, &then, &error)) {
                versionsDialog->setNote(error);
                return;
            }
            LabelComparison::Options options;
            options.fitsBadly = 0.98;   // here every change counts
            options.everyImage = true;
            const LabelComparison::Result result = LabelComparison::compare(project, then, options);
            versionsDialog->setNote(result.differences.isEmpty() ? tr("No object is different now.") : tr("%n difference(s).", nullptr, int(result.differences.size())));
            if (!result.differences.isEmpty())
                showDifferences(result, version.name);
        });
        connect(versionsDialog, &VersionsDialog::restoreRequested, this, [this](const ProjectVersion &version) {
            if (QMessageBox::question(versionsDialog, tr("Go Back"), tr("The labels, classes and settings become those of \"%1\". How they are now is kept as a version first.").arg(version.name))
                != QMessageBox::Yes)
                return;
            QString error;
            const bool ok = saveVersion(tr("Before going back to \"%1\"").arg(version.name), QString(), &error) && goBackToVersion(version.id, &error);
            versionsDialog->setProjectFile(currentProjectPath);
            versionsDialog->setNote(ok ? tr("The labels are as they were in \"%1\". Undo takes that back.").arg(version.name) : error);
        });
        connect(versionsDialog, &VersionsDialog::imagesRequested, this, [this](const ProjectVersion &version) {
            const std::shared_ptr<void> still = holdProjectStill();
            ProjectVersions::Changes changes;
            ProgressRunner::run(versionsDialog, tr("Check Images"), tr("Image %1 of %2"), [&](const ProgressRunner::Progress &progress) {
                changes = ProjectVersions::compareImages(project, currentProjectPath, version.id, progress);
            });
            QStringList said;
            if (!changes.changed.isEmpty())
                said << tr("%n image(s) are other files now: %1", nullptr, int(changes.changed.size())).arg(changes.changed.mid(0, 5).join(QStringLiteral(", ")));
            if (!changes.gone.isEmpty())
                said << tr("%n image(s) are gone: %1", nullptr, int(changes.gone.size())).arg(changes.gone.mid(0, 5).join(QStringLiteral(", ")));
            if (changes.isNew > 0)
                said << tr("%n image(s) are new", nullptr, changes.isNew);
            versionsDialog->setNote(said.isEmpty() ? tr("The images are the same files as then.") : said.join(QStringLiteral("; ")) + QLatin1Char('.'));
        });
        connect(versionsDialog, &VersionsDialog::exportRequested, this, [this](const ProjectVersion &version) {
            // The usual export, of the version: as a project of its own for as long.
            Project then;
            QString error;
            if (!ProjectVersions::open(currentProjectPath, version.id, project, &then, &error)) {
                versionsDialog->setNote(error);
                return;
            }
            exportProject(then, tr("Export \"%1\"").arg(version.name));
        });
        connect(versionsDialog, &VersionsDialog::removeRequested, this, [this](const ProjectVersion &version) {
            if (QMessageBox::question(versionsDialog, tr("Delete a Version"), tr("Delete the version \"%1\"? It cannot be brought back.").arg(version.name)) != QMessageBox::Yes)
                return;
            ProjectVersions::remove(currentProjectPath, version.id);
            versionsDialog->setProjectFile(currentProjectPath);
        });
    }
    versionsDialog->setProjectFile(currentProjectPath);
    versionsDialog->show();
    versionsDialog->raise();
}

// ---- several into one ---------------------------------------------------------------------------

void PicAnnotate::mergeDatasets()
{
    MergeDialog dialog(this);
    if (!currentProjectPath.isEmpty() && !hasUnsavedChanges())
        dialog.addSource(currentProjectPath);
    if (dialog.exec() != QDialog::Accepted || !confirmDiscardChanges())
        return;
    QString error;
    DatasetMerge::Result result;
    if (!mergeInto(dialog.sources(), dialog.folder(), dialog.options(), &result)) {
        if (!result.error.isEmpty())
            QMessageBox::warning(this, tr("Merge Datasets"), result.error);
        return;
    }
    RecentPaths::remember(RecentPaths::Datasets, dialog.folder());
    QMessageBox::information(this, tr("Merge Datasets"), tr("%1 images with %2 objects are in %3 now, with project.json for their labels.").arg(result.images).arg(result.objects)
                                                                 .arg(RemoteDisk::shown(dialog.folder())) + QStringLiteral("\n\n") + result.notes.join(QLatin1Char('\n')));
}

bool PicAnnotate::mergeInto(const QVector<DatasetMerge::Source> &sources, const QString &folder, const DatasetMerge::Options &given, DatasetMerge::Result *result)
{
    const QString file = folder + QStringLiteral("/project.json");
    ProgressRunner::run(this, tr("Merge Datasets"), tr("Image %1 of %2"), [&](const ProgressRunner::Progress &progress) {
        DatasetMerge::Options options = given;
        options.progress = [&progress](const QString &, int done, int total) { return progress(done, total); };
        Project merged;
        *result = DatasetMerge::merge(sources, folder, options, &merged);
        if (result->ok && !merged.save(file, &result->error))
            result->ok = false;
    });
    return result->ok && openProjectFile(file);
}
