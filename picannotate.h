#ifndef PICANNOTATE_H
#define PICANNOTATE_H

#include <QHash>
#include <QMainWindow>
#include <QPointer>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QStringListModel>
#include <QVector>

#include <atomic>
#include <functional>
#include <memory>
#include <utility>

#include "io/exportcheck.h"
#include "ai/imageindex.h"
#include "ai/labelcomparison.h"
#include "ai/modelspec.h"
#include "core/annoshape.h"
#include "core/project.h"
#include "io/datasetcheck.h"
#include "io/datasetdetector.h"
#include "io/datasetmerge.h"
#include "io/modelanswers.h"
#include "io/modelruns.h"
#include "ui/lookalikesdialog.h"

QT_BEGIN_NAMESPACE
namespace Ui {
class PicAnnotate;
}
QT_END_NAMESPACE

class ActionRegistry;
class ExplorerWindow;
class FieldWalkBar;
class QMenu;
class QDragEnterEvent;
class QDropEvent;
class VlmCheckRun;
struct DatasetChange;
class ClassifyDialog;
class AiFindDialog;
class Dictation;
class EditHistory;
class SoundWindow;
class TextWindow;
class SuggestRun;
class SuggestDialog;
class ClassProposer;
class VideoList;
class DatasetWizard;
class ScreensDialog;
class ScreenWindow;
class VlmFindRun;
class HistoryDialog;
class VersionsDialog;
class DetectorTrainWindow;
class ImageClassRun;
class ScoreRun;
class AnnotationController;
class AutoAnnotator;
class AutoTrackRun;
class FollowRun;
class LiveTrackRun;
class LabelMistakeRun;
class QSpinBox;
class MistakesDialog;
class SimilarDialog;
struct LabelMistake;
class ClipController;
class LabelPanel;
class FrameListPanel;
class ImageAdjustPanel;
class ImageClassPanel;
class MediaPanel;
class FrameNavigator;
class ShapeTablePanel;
class PredictionController;
class PredictionPanel;
class PredictionStore;
class FieldsPanel;
class OutlineRun;
class QProgressBar;
class QProgressDialog;
class ReviewBar;
class SamController;
class StatusInfo;
class TextPanel;
class TrainWindow;
class DatasetCheckDialog;
class CompareDialog;
class DraftWriter;
class DraftsDialog;
class WelcomeOverlay;
class McpHost;
class QLabel;
class PlaceStatus;
class ShortLabel;
class PaliGemmaMaskEncoder;
class TrackPanel;
class TrackController;
class QActionGroup;
class QDockWidget;
class QThreadPool;
class QTimer;
struct ImportOptions;
struct ImportedDataset;

class PicAnnotate : public QMainWindow
{
    Q_OBJECT

public:
    PicAnnotate(QWidget *parent = nullptr);

    // Adds AI > Agents (MCP) and shows in the status bar what agents do.
    void setMcpHost(McpHost *host);

    // A project, a folder, a video or a picture that was given on the command line.
    void openAtStart(const QString &path);
    ~PicAnnotate();

protected:
    // Offers to save unsaved annotations, then stores the window and dock
    // arrangement. Exit goes through close() so this runs for both the menu item
    // and the title-bar button.
    void closeEvent(QCloseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private slots:
    void on_actionOpen_Project_triggered();
    void on_actionOpen_Folder_triggered();
    void on_actionOpen_Image_triggered();
    void on_actionOpen_Video_triggered();
    void on_actionOpen_Annotation_triggered();
    void on_actionImport_Dataset_triggered();
    void on_actionExport_Dataset_triggered();
    void on_actionNext_Frame_triggered();
    void on_actionPrevious_Frame_triggered();
    void on_actionExit_triggered();
    void on_actionZoom_In_triggered();
    void on_actionZoom_Out_triggered();
    void on_actionFit_Window_triggered();
    void on_actionActual_Size_triggered();
    void on_actionReset_Layout_triggered();
    void on_actionShow_Keypoint_Names_toggled(bool checked);
    void on_actionSave_triggered();
    void on_actionSave_As_triggered();
    void on_actionSave_Directory_triggered();
    void on_actionEdit_Label_triggered();
    void on_actionPreferences_triggered();
    void on_actionAbout_triggered();
    void on_actionAuto_Save_toggled(bool checked);
    void on_actionDisplay_RectBox_toggled(bool checked);
    void on_actionDisplay_Label_toggled(bool checked);
    void on_actionClear_Frame_Annotations_triggered();
    void on_actionMark_Frame_Done_triggered(bool checked);
    void on_actionBoxes_Complete_triggered(bool checked);
    void on_actionAll_Boxes_Complete_triggered();
    void on_actionModel_Manager_triggered();
    void onShortcutsTriggered();
    void on_actionCreate_Dataset_triggered();
    void on_actionCheck_Dataset_triggered();
    void on_actionTraining_Words_triggered();

    void onDrawToolTriggered();
    void onRectDrawn(const QRectF &imageRect);
    void onMultiPointShapeDrawn(ShapeType type, const QVector<QPointF> &points);
    void onShapeGeometryChanged(int shapeIndex, const QRectF &imageRect);
    void onShapeRotationChanged(int shapeIndex, double degrees);
    void onMultiPointShapeGeometryChanged(int shapeIndex, const QVector<QPointF> &points);
    void onShapeVisibilityChanged(int shapeIndex, const QVector<int> &visibility);
    void onDeleteRequested(const QVector<int> &shapeIndices);
    void onFrameAnnotationsChanged(int frameIndex);
    void onTracksChanged();
    void onFrameRequested(int index);
    void onStartTrackingRequested();
    void onTrackSelected(int trackId);
    void onDeleteTrackRequested(int trackId);
    void onDeleteKeyframeRequested(int trackId, int frameIndex);
    void onEndTrackRequested(int trackId, int frameIndex);
    void onToggleOutsideRequested(int trackId, int frameIndex);
    void onToggleOccludedRequested(int trackId, int frameIndex);
    void onFrameListContextMenu(int frameIndex, const QPoint &globalPos);
    void onShapeVisibilityToggled(int shapeIndex);
    void onShapeLockToggled(int shapeIndex);
    void onImageTextsEdited(int frameIndex, const QVector<ImageText> &texts);
    // Ticks a class of the current image on or off.
    void toggleImageClass(int classId);
    void onImageClassesEdited(const ImageClassSet &classes, int removed, const QString &undoText);
    void onShapeTextEdited(int frameIndex, const QString &shapeId, const ShapeText &text);
    // Points the Text panel at the current frame and selected shape.
    void refreshTextPanel();
    void onCurrentLabelChanged(int labelId);
    void onRemoveClassRequested(int labelId);
    void onLabelSchemaChanged();
    void onTrackingStarted(int trackId);
    void onTrackingStopped();

    // ---- unsaved-changes tracking -------------------------------------------
    void onUndoCleanChanged(bool clean);
    void onAutoSaveTimeout();

    // ---- model-assisted annotation -----------------------------------------
    void onRunModelOnFrameRequested();
    void onRunModelOnAllFramesRequested();
    // With what the Predictions panel says.
    // Sets the runner up as the Predictions panel says.
    void prepareModelRun();
    void runModelOn(const QList<int> &frames);
    void onPredictionRunFinished(int framesProcessed, int totalDetections, const QString &error);
    void onPredictionsChangedForFrame(int frameIndex);
    void onAcceptPredictionRequested(int frameIndex, const QString &predictionId);
    void onRejectPredictionRequested(int frameIndex, const QString &predictionId);
    void onAcceptFramePredictionsRequested(int frameIndex);
    void onAcceptAllPredictionsRequested();
    void onRejectAllPredictionsRequested();

    // ---- interactive SAM ----------------------------------------------------
    void onSamToolToggled(bool checked);
    void onSamPromptChanged(const QVector<QPointF> &positivePoints,
                            const QVector<QPointF> &negativePoints, const QRectF &box);
    void onSamCommitRequested();
    void onSamCancelled();
    void onSamActiveChanged(bool active);
    void onSamFailed(const QString &message);

    // ---- CLIP zero-shot classification --------------------------------------
    void onClassifySelectedShapeTriggered();
    void onClassifyUnlabelledOnFrameTriggered();
    void onClipFinished(int classified, int skipped, const QString &error);

private:
    void setupDocks();
    void setupPanelsMenu();
    void saveLayout();
    void restoreLayout();

    // ---- saving and unsaved-changes tracking --------------------------------

    // Writes the project and, on success, marks the undo stack clean and drops
    // any autosave for it. The single place a successful save is recorded.
    bool saveProjectTo(const QString &filePath);

    // Ctrl+S: saves straight to the current project path once one exists, and
    // only falls back to a dialog when it does not.
    bool saveProjectOrPromptForPath();
    bool promptForPathAndSave();

    bool hasUnsavedChanges() const;
    bool hasUnsavedPredictions() const;

    // Returns true when it is safe to throw the current annotations away, having
    // offered to save them first. False means the caller must abort.
    bool confirmDiscardChanges();

    void updateWindowModifiedState();

    // ---- autosave -----------------------------------------------------------
    void applyAutoSaveSettings();

    // Where a recovery copy for the open source belongs: beside the project file
    // once it has one, otherwise under the application data folder keyed by a
    // hash of the source path.
    QString autoSavePath() const;
    void autoSaved(bool ok, int step);
    void saveBeside(const QString &path, bool inPlace, bool byHand);
    void removeAutoSave();

    // Offers a recovery file that is newer than whatever was just opened.
    void offerAutoSaveRecovery();

    // ---- display preferences -----------------------------------------------

    // Pushes the stored canvas preferences onto the actions and the view, so the
    // menu checkmarks and what is drawn cannot disagree.
    void applyDisplaySettings();
    // How sure a model has to be, and when two of its boxes are one, as chosen in Preferences.
    void applyDetectorSettings();

    // ---- label constraints --------------------------------------------------

    // LabelClass::allowedTypes is only meaningful if something enforces it.
    // These disable the tools a class cannot be drawn with, and reject a shape
    // that arrives anyway (SAM commits, for instance, do not go through a tool).
    void updateDrawToolsForLabel(int labelId);
    bool labelAllowsType(int labelId, ShapeType type);

    void displayCurrentFrame();
    // Right after opening a video, a jump far into it has to wait until it is certain which
    // picture that is. Cancelled, the window stays where it was. False when it is waiting for
    // one already, which then is this one.
    bool waitForFrame();
    // On the canvas: that this image of another computer is still on its way. Empty: no more.
    void showImageIsComing(const QString &path);
    void refreshShapes();

    // The status bar's model field: the detector a model run would use.
    void updateModelStatus();

    // ---- selection, clipboard and classes (U6, U8) --------------------------
    // The selected shapes as plain ones, without track or lock.
    QVector<AnnoShape> copiesOfSelection() const;
    void copySelection();
    void pasteClipboard();
    void pasteShapes(const QVector<AnnoShape> &shapes, bool offsetIfOverlapping,
                     const QString &commandText);
    void duplicateSelection();
    void repeatPreviousFrame();
    void convertBoxPolygons();
    void updateWelcomeOverlay();
    // Follows the box at `shapeIndex` on the current frame through the video.
    bool startTrackingShape(int shapeIndex, QString *error);
    // Puts a dataset that has been read into the project, as one undo step when
    // it belongs to the open source, or as a new source otherwise.
    IoReport applyImportedDataset(const ImportedDataset &dataset, const ImportOptions &options,
                                  const QString &formatName, const IoReport &read);
    // The encoder PaliGemma's segmentation samples need, or null.
    std::shared_ptr<PaliGemmaMaskEncoder> loadMaskEncoder(QString *error = nullptr) const;
    void applyClassKey(int number);

    // ---- navigation (U11) -----------------------------------------------------
    void jumpToUnannotated(int step);
    void jumpToKeyframe(int step);
    // Timeline marks are rebuilt once per event-loop turn, however many edits
    // asked for it.
    void scheduleTimelineMarkers();
    void updateTimelineMarkers();

    // Keeps the image-adjustment panel in the canvas's top-right corner.
    bool eventFilter(QObject *watched, QEvent *event) override;
    void placeImageAdjustPanel();

    // Sets every shape at `shapeIndices` on the current frame to `labelId`,
    // skipping shapes the class does not allow. One undo step. Returns how
    // many were skipped.
    int relabelShapes(const QVector<int> &shapeIndices, int labelId, const QString &commandText);

    // The class for a shape just drawn: the current class, or the picker's
    // choice when Preferences asks for one. -1 means discard the shape.
    int labelForNewShape(ShapeType type);
    void noteLabelUsed(int labelId);

    // Hide state is per shape on a frame, and per track across frames.
    static QString hideKey(const AnnoShape &shape);
    QSet<int> hiddenIndicesFor(const QVector<AnnoShape> &shapes) const;
    void updateFrameDoneAction();
    void keepDatasetSplit(const IoReport &report);

    // ---- training sets for vision-language models ---------------------------
    DatasetCheck::Result runDatasetCheck(DatasetCheck::Options options);
    ExportOptions checkedExport() const;
    void showCheckedFrame(int frame, const QVector<int> &shapes);
    // ---- texts written by a model (picannotate_ai.cpp) -----------------------
    void setupAiCommands();
    void openDraftsDialog();
    // Looks through all images, so only after something changed.
    void countDrafts();
    void showDraftsWaiting();
    int imagesWithDrafts = 0;
    void goToNextDraft();
    void showTextPanel();
    void makeRoomToType(QDockWidget *dock, QWidget *field);
    void acceptDraftsHere();
    void discardDraftsHere();
    void discardAllDrafts();
    DraftWriter *draftWriter = nullptr;
    QPointer<DraftsDialog> draftsDialog;

    // ---- finding by text, outlines and tracks (picannotate_find.cpp) ----------
    void setupFindCommands();
    void showFindByText();
    // What to look for: what is written in the panel, else the project's classes.
    QStringList phrasesToFind() const;
    void makeOutlines();
    void findTracks();
    // A run that failed, with the way to the Model Manager when its model is missing.
    void showModelProblem(const QString &title, const QString &problem, ModelTask task);
    // The progress window of a run that may not be disturbed.
    void showRunProgress(const QString &title, const QString &text, int steps, const std::function<void()> &cancel);
    void moveRunProgress(int done, const QString &text);
    void closeRunProgress();
    OutlineRun *outlineRun = nullptr;
    AutoTrackRun *autoTrackRun = nullptr;
    void followShapes();
    void askAboutCost(double spent, double limit);
    void showExportCheck(const ExportCheck::Result &result, bool changed);
    LiveTrackRun *liveTrack = nullptr;

    // ---- picannotate_easier.cpp
    QMenu *menuRecent = nullptr;
    QMap<QString, QMenu *> aiGroups;
    void setupEasier();
    void groupAiMenu();
    void noteOpened(const QString &path);
    void fillRecent();
    // A folder, a project, a video or a picture, whatever it is.
    bool openAny(const QString &path);
    bool takesDrop(QEvent *event);
    void showFirstSteps();
    void moveSelectedShapes(const QPointF &by);
    bool movedTogether(int shapeIndex, const QVector<QPointF> &was, const QVector<QPointF> &is);
    void showUnread(const QList<int> &frames);
    bool stepInList(int step);
    void openFolderAsked(const QString &folderPath);
    bool openVideoFile(const QString &fileName);
    bool openImageFile(const QString &fileName);
    void setupLiveTracking();
    void showLiveModels();
    void showLiveState();
    // Begins, pauses or goes on.
    void toggleLiveTracking();
    void startLiveTracking(const QStringList &only);
    static bool simpleTrackerFiles(QString *backbone, QString *neckhead, QString *error);
    FollowRun *followRun = nullptr;

    // ---- painting (picannotate_paint.cpp) --------------------------------------
    using Rings = QVector<QVector<QPointF>>;
    void setupPaintCommands();
    // Does `change` to the selected outline, or makes a new one with it.
    void paint(const std::function<Rings(const Rings &)> &change, bool erase, const QVector<QPointF> &path, const QString &text);
    // The selected outlines as objects: each the indices of its parts.
    QList<QVector<int>> selectedOutlines(bool *locked = nullptr) const;
    Rings ringsOf(const QVector<int> &parts) const;
    // Gives the object `parts` these outlines, or adds a new one of class `labelId` when
    // there are none. Its shapes stay selected; returns their ids.
    QStringList setOutline(const QVector<int> &parts, const Rings &rings, int labelId, const QString &text);
    static QString freeObjectGroup(const QVector<AnnoShape> &shapes);
    bool isShapeLocked(const AnnoShape &shape) const;
    void selectShapesById(const QStringList &ids);
    bool outlinesFor(const QString &title, int least, QList<QVector<int>> *objects);
    void joinOutlines();
    bool cutOutlines();   // false when nothing would be left
    void fillOutlines();
    void simplifyOutlines();
    // Points before and after.
    std::pair<int, int> simplifySelected(double tolerance);
    QList<QAction *> paintTools;
    QSpinBox *brushSize = nullptr;

    // ---- shapes together, and quicker work (picannotate_shapes.cpp) -------------
    void setupShapeCommands();
    void bendOutlines(bool curved);
    void turnIntoPolygons();
    // Runs `edit` on a copy of the project's state and makes it one step to undo; the text
    // it returns is said in the status bar. False when `edit` returns false.
    bool editState(const QString &undoText, const std::function<bool(ProjectAnnotationState &, QString *say)> &edit);
    QStringList selectedRefs() const;
    void cutAlong(const QVector<QPointF> &line);
    void groupSelection(bool together);
    void linkSelection();
    void removeLinks();
    void refreshLinks();
    void orderSelection(bool front);
    void toggleMark(const char *attribute, const QString &name);
    void copyAhead();
    void editTracks(const QString &what);
    void makeTrackOfBoxes();
    void turnView(double by);
    // Fills in fields, one object after the other.
    void startFieldWalk();
    void stepFieldWalk(int by);
    void showFieldWalk();
    struct FieldStep
    {
        int frame = -1;
        QString shape;
        QString field;
    };
    QVector<FieldStep> fieldSteps;
    int fieldStep = 0;
    FieldWalkBar *fieldWalkBar = nullptr;
    QAction *snapAction = nullptr;
    QAction *oneEachAction = nullptr;
    // A shape that was drawn by hand with any tool, not one that was pasted, tracked or accepted:
    // adds it, and goes on to the next image when that is wanted after each.
    void addDrawnShape(const AnnoShape &shape);

    // ---- the whole dataset (picannotate_explore.cpp) ---------------------------
    void setupExploreCommands();
    // False when nothing is open. `page`: ExplorerWindow::Page
    bool openExplorer(int page);
    // Asks SimilarImages, whose answer goes to `done` instead of its own window.
    void askSimilar(const std::function<bool(QString *error)> &ask,
                    const std::function<void(const QVector<ImageIndex::Match> &, const QString &)> &done);
    void showExplored(int frame, const QString &shape);
    // How many images or objects were changed. One step to undo.
    int changeDataset(const DatasetChange &change);
    void leaveOut(const QList<int> &frames, bool out);
    QStringList knownTags() const;
    std::function<void(const QVector<ImageIndex::Match> &, const QString &)> similarAnswer;
    VlmCheckRun *vlmCheckRun = nullptr;
    QPointer<ExplorerWindow> explorer;
    QMenu *menuDataset = nullptr;
    QAction *leaveOutAction = nullptr;

    // ---- how good a model is, other labels, look-alikes (picannotate_scores.cpp) --
    void setupScoreCommands();
    // Has a model look at these images, or at all that are labelled; `done` gets the run.
    bool startScoring(ModelTask task, const QList<int> &frames, const std::function<void(const ModelRun &, const QString &)> &done, QString *error);
    void compareLabels();
    // False with an empty `error` when it was stopped.
    bool compareLabelsWith(const QString &path, LabelComparison::Result *result, QString *error);
    void showDifferences(const LabelComparison::Result &result, const QString &name);
    // As one step to undo; how many.
    int takeTheirs(const QVector<LabelMistake> &differences);
    void findAlike();
    QVector<LookAlike> selectedExamples(bool counter) const;
    bool startFindingAlike(const QVector<LookAlike> &examples, const QList<int> &frames, double likeness, QString *error);
    ScoreRun *scoreRun = nullptr;
    std::function<void(const ModelRun &, const QString &)> scoreAnswer;
    QPointer<LookAlikesDialog> alikeDialog;
    bool alikeRunning = false;
    double alikeThresholdBefore = 0.25;

    // ---- sound (picannotate_sound.cpp) ------------------------------------------
    void setupSoundCommands();
    bool openSound();
    QPointer<SoundWindow> soundWindow;

    // Folders of videos and of texts: picannotate_media.cpp.
    void setupMediaCommands();
    bool openTexts(const QString &folder);
    bool openOtherMedia(const QString &folder);
    bool openVideoOfFolder(const QString &path);
    void createDatasetWith(DatasetWizard *wizard);
    QPointer<TextWindow> textWindow;

    // One window for everything that models can suggest: picannotate_suggest.cpp.
    void setupSuggestCommands();
    void openSuggest();
    void startSuggesting(const QList<int> &frames);
    void suggestEnded();
    void acceptSuggestedImage();
    void nextSuggested();
    SuggestRun *suggestRun = nullptr;
    ClassProposer *classProposer = nullptr;
    QPointer<SuggestDialog> suggestDialog;
    QList<int> suggestedFrames;
    QString placeBeforeSuggest;
    VideoList *videoList = nullptr;
    QDockWidget *videosDock = nullptr;
    Dictation *dictation = nullptr;
    QAction *videoSoundAction = nullptr;

    // ---- labelling screens (picannotate_screens.cpp) -----------------------------
    void setupScreenCommands();
    void openScreens(int page = -1);
    void openScreen(const Screen &screen, bool tryOut);
    // Choices of a screen that are classes of the image as well.
    void takeScreenClasses(int frame, const QStringList &holds, const QStringList &of);
    QPointer<ScreensDialog> screensDialog;
    QPointer<ScreenWindow> screenWindow;
    QPointer<QLabel> canvasAway;            // stands in the canvas's place while it is lent

    // ---- AI services (picannotate_services.cpp) ----------------------------------
    void setupServiceCommands();
    void setupRemoteCommands();
    // Labels of images that lie on another computer are kept on both: the project here has a
    // copy beside the images, and one that is saved there has a copy here.
    void keepSecondCopy(const QString &filePath);
    QString ownProjectPath() const;
    // A locked project's images go to no service on the internet.
    void takeProjectLock();
    void openAiFind();
    void showFindResult();
    VlmFindRun *findRun = nullptr;
    QPointer<AiFindDialog> aiFindDialog;
    QAction *stayHereAction = nullptr;

    // ---- versions, history, merging (picannotate_versions.cpp) -------------------
    void setupVersionCommands();
    void showImageHistory();
    // One step to undo. False when the image is labelled like this already.
    bool restoreFrame(int frame, const FrameAnnotations &state);
    void openVersions();
    bool saveVersion(const QString &name, const QString &note, QString *error);
    bool goBackToVersion(const QString &id, QString *error);
    void mergeDatasets();
    // Merges and opens what came of it.
    bool mergeInto(const QVector<DatasetMerge::Source> &sources, const QString &folder, const DatasetMerge::Options &options, DatasetMerge::Result *result);
    void exportProject(Project &project, const QString &title);
    EditHistory *editHistory = nullptr;
    QPointer<HistoryDialog> historyDialog;
    QPointer<VersionsDialog> versionsDialog;

    // ---- training a detector, classes of images (picannotate_train.cpp) ---------
    void setupTrainCommands();
    void openDetectorTraining();
    void makeRoomForTraining(const std::function<void()> &then);
    void classifyImages();
    // By name, new ones are added. How many images changed; one step to undo.
    int giveImageClasses(const QHash<int, QStringList> &classes);
    ImageClassRun *imageClassRun = nullptr;
    QPointer<ClassifyDialog> classifyDialog;
    QPointer<DetectorTrainWindow> detectorTrainWindow;

    // ---- wrong labels, similar images (picannotate_curate.cpp) ----------------
    void setupCurateCommands();
    void findMistakes();
    void connectMistakes();
    void showMistake(const LabelMistake &mistake);
    // Puts the label right as the model sees it. False when it is not there any more.
    bool correctMistake(const LabelMistake &mistake);
    // Objects of several parts in the labels compared with last, by image and number there: the
    // number they got here.
    QMap<std::pair<int, QString>, QString> theirObjects;
    // The index of a shape by LabelMistakes::refOf(), or -1.
    int shapeByRef(int frame, const QString &ref) const;
    // Something drawn dashed on a frame that is no prediction of the store; -1 for none.
    void setSuggestion(int frame, const Prediction &what);
    void findSimilar();
    // How many images did not have the class before. One undo step.
    int giveImageClass(const QList<int> &frames, int classId);
    QImage thumbnailOf(int frame, const QSize &size) const;
    LabelMistakeRun *mistakeRun = nullptr;
    SimilarImages *similarImages = nullptr;
    QPointer<MistakesDialog> mistakesDialog;
    QPointer<SimilarDialog> similarDialog;
    QSet<QString> rightLabels;   // LabelMistake::key() of what the user found right
    int suggestionFrame = -1;
    Prediction suggestion;
    QPointer<QProgressDialog> runProgress;
    // Moved itself: QProgressDialog::setValue() lets other events through, and the end of the
    // run, being one of them, deletes the dialog while it is still at work.
    QPointer<QProgressBar> runBar;
    QString runTitle;                        // of the run that is going on
    bool runsForAgent = false;   // an agent started it: no windows over it

    // ---- checking what is done, and fields of shapes (picannotate_review.cpp) --
    void setupReviewCommands();
    bool isWaitingForReview(int frame) const;
    void updateReviewBar();
    void setReviewStatus(int frame, ReviewStatus status, const QString &note = QString());
    // False when the question was cancelled.
    bool askWhatToFix();
    void goToNextToReview();
    void refreshFieldsPanel();
    void onFieldChanged(int frame, const QStringList &shapes, const QString &field, const QVariant &value);
    // On a track it goes for the whole track, unless the field may change on it.
    void setShapeField(int frame, const QVector<int> &indices, const QString &field, const QVariant &value);
    ReviewBar *reviewBar = nullptr;
    QAction *reviewAction = nullptr;
    bool reviewOnlyDone = false;   // see FrameSearch::hasDoneFrames()
    FieldsPanel *fieldsPanel = nullptr;

    // ---- training, and what came of it (picannotate_ai.cpp) ------------------
    void refreshMediaPanel();
    void openTrainWindow();
    // Without a path it asks for the answers.
    void compareModel(const QString &answers = QString());
    void showComparedImage(const ModelAnswers::Image &image);
    QPointer<TrainWindow> trainWindow;
    QPointer<CompareDialog> compareDialog;

    void trainOnPairs(const DatasetCheck::Result &result, const QVector<QPair<int, int>> &pairs);
    void editTrainingWords(QWidget *parent);
    QPointer<DatasetCheckDialog> checkDialog;

    // Opens a folder of images. When it holds a dataset, or belongs to one, shows
    // what was found and opens the images with their labels.
    void openFolderPath(const QString &folder);
    bool openPlainFolder(const QString &folder);
    // The same for File > Import Dataset with the type left open: the labels go
    // onto the open images when they belong to them.
    void importDetected(const ImportOptions &options);
    static DatasetDetector::Result detectWithProgress(QWidget *parent, const QString &folder);
    // Replaces the open source by the dataset's own images and labels.
    IoReport openDataset(const ImportedDataset &dataset);
    void refreshTrackPanel();
    void refreshImageClassPanel();
    void refreshPredictions();

    // Locks out everything that would move the playhead or edit annotations
    // while a batch model run owns them.
    void setModelRunUiActive(bool active);

    // Locks out every control that would move the playhead while a tracking run
    // owns it — playback, scrubbing, the frame list and the step actions.
    void setTrackingUiActive(bool active);

    // Open/import actions and the SAM tool, which must not run alongside a
    // tracking or batch-inference run.
    void setSourceActionsEnabled(bool enabled);
    // `predictions`: those that were saved with the project, if that is what was opened.
    void onSourceOpened(const ProjectPredictions &predictions = {});
    // Nothing may write to the project while a thread reads it, and the window's timers and
    // answers go on behind a progress window: playback and tracking stop, a CLIP result still on
    // its way is dropped, and drafts wait for as long as what is returned lives.
    std::shared_ptr<void> holdProjectStill();
    // The project as a file at `filePath` is to hold it, with the predictions.
    ProjectSnapshot snapshotFor(const QString &filePath) const;

    // The images the Create Dataset wizard wrote, in place of what is open.
    bool openCreatedDataset(const QString &imageDirectory);

    // Offered separately from onSourceOpened(): a dataset import or a wizard run
    // has just written the annotations itself and must not be second-guessed by
    // a stale recovery file.
    void offerRecoveryAfterOpen();
    // `check`: reads an export back, offered beside the report.
    void showIoReport(const QString &title, const IoReport &report, const std::function<void()> &check = {});

    // Opens a saved project with its source. When the source has moved, asks
    // the user to locate it and retries, so annotations are never stranded.
    bool openProjectFile(const QString &filePath);
    // A video with the project file that belongs to it, chosen one after the other.
    bool openVideoWithAnnotations(const QString &videoPath, const QString &annotationPath);
    // Shows a project that was read from `filePath`, with what is to be said about it.
    void projectLoaded(const QString &filePath, const ProjectLoadResult &result, bool relinked);

    Ui::PicAnnotate *ui;
    Project project;
    FrameListPanel *framePanel = nullptr;
    ImageAdjustPanel *imageAdjustPanel = nullptr;
    ShapeTablePanel *shapeTable = nullptr;

    // Shapes hidden from the canvas this session (see hideKey()).
    QSet<QString> hiddenShapeKeys;
    AnnotationController *annotations;
    LabelPanel *labelPanel;
    FrameNavigator *frameNavigator;
    TrackPanel *trackPanel;
    TrackController *trackController;

    PredictionStore *predictionStore;
    PredictionController *predictionController;
    AutoAnnotator *autoAnnotator;
    PredictionPanel *predictionPanel;
    SamController *samController;
    ClipController *clipController;
    StatusInfo *statusInfo = nullptr;

    // Icons, default shortcuts and saved overrides for every command.
    ActionRegistry *actionRegistry = nullptr;

    // The draw tools, Select and SAM: exactly one is checked at a time.
    QActionGroup *toolGroup = nullptr;
    QAction *actionSelectTool = nullptr;
    QAction *actionPlayPause = nullptr;
    QAction *actionShortcuts = nullptr;

    // Shapes copied with Ctrl+C, and the frame they came from.
    QVector<AnnoShape> shapeClipboard;
    int clipboardFrame = -1;
    // The names their classes had, for when another source has been opened since.
    QHash<int, QString> clipboardClasses;
    bool clipboardFromBefore = false;

    bool timelineMarkersPending = false;

    // Most recently used classes first, for the class picker.
    QList<int> recentLabelIds;

    // Where an explicit save last went, so Ctrl+S can stop opening a dialog.
    QString currentProjectPath;

    QTimer *autoSaveTimer;
    QTimer *exactFramesTimer = nullptr;
    std::atomic<int> waitedFrame{-1};

    // Autosaves are written here, one at a time, off the UI thread.
    QThreadPool *autoSavePool = nullptr;
    // The project's copy on another computer. Its own: a save must not wait for the network.
    QThreadPool *copyPool = nullptr;
    bool autoSaveRunning = false;
    QString keptAsOpened;              // the project whose file was copied before the first autosave

    // Set when the annotations differ from the project file without the undo
    // stack knowing: restored from a recovery copy, imported into a freshly
    // opened source, or relinked to a moved source. hasUnsavedChanges() has to
    // consider both.
    bool unsavedOutsideUndo = false;

    // The frame that displayCurrentFrame() showed last, -1 for none of this source.
    int shownFrame = -1;

    // Set while a tracking or batch-inference run owns the playhead. Autosave
    // skips its tick then: those runs write a keyframe per frame, and saving in
    // the middle of one buys nothing and stalls the run.
    bool runInProgress = false;

    QDockWidget *labelDock = nullptr;
    QDockWidget *trackDock = nullptr;
    QDockWidget *navigatorDock = nullptr;
    QDockWidget *predictionDock = nullptr;
    QDockWidget *textDock = nullptr;
    QDockWidget *imageClassDock = nullptr;
    ImageClassPanel *imageClassPanel = nullptr;
    TextPanel *textPanel = nullptr;
    QDockWidget *mediaDock = nullptr;
    MediaPanel *mediaPanel = nullptr;
    WelcomeOverlay *welcomeOverlay = nullptr;

    // Lets agents use the window over MCP; its tools work on the members here.
    friend class McpTools;
    McpHost *mcpHost = nullptr;
    QLabel *agentStatus = nullptr;
    PlaceStatus *placeStatus = nullptr;      // where AI models run
    ShortLabel *doingNow = nullptr;          // and what they do

    // Captured once the default arrangement is built, so Reset Layout has
    // something to go back to after the user has rearranged things.
    QByteArray defaultLayoutState;
    QByteArray defaultLayoutGeometry;
};
#endif // PICANNOTATE_H
