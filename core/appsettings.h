#ifndef APPSETTINGS_H
#define APPSETTINGS_H

// One place for the persisted user preferences and their defaults.
//
// Settings that already have an owner are deliberately absent: the preferred
// execution provider belongs to ModelManager (preferredProvider() /
// setPreferredProvider()) and last-used directories belong to RecentPaths.
// Reading or writing their QSettings keys directly from here would be the
// second spelling that lets the two copies drift apart.
namespace AppSettings {

// ---- autosave -------------------------------------------------------------
bool autoSaveEnabled();
void setAutoSaveEnabled(bool enabled);

// Minutes between autosave writes. Clamped to a sane range on read, so a
// hand-edited settings file cannot produce a timer that fires continuously.
int autoSaveIntervalMinutes();
void setAutoSaveIntervalMinutes(int minutes);

inline constexpr int kMinAutoSaveMinutes = 1;
inline constexpr int kMaxAutoSaveMinutes = 120;
inline constexpr int kDefaultAutoSaveMinutes = 2;

// Save what models found and nobody has accepted yet in the project file too.
bool keepPredictions();
void setKeepPredictions(bool keep);

// ---- canvas display -------------------------------------------------------
//
// All three default to the behaviour the application had before they existed,
// so upgrading does not silently change what the canvas shows.
bool showShapes();
void setShowShapes(bool show);

bool showShapeLabels();
void setShowShapeLabels(bool show);

bool showKeypointNames();
void setShowKeypointNames(bool show);

// Open a class list at the pointer after each new shape, instead of using the
// current class.
bool askClassAfterDrawing();
void setAskClassAfterDrawing(bool ask);

// Keep drawn and edited shapes inside the image.
bool clampShapesToImage();
void setClampShapesToImage(bool clamp);

// What the plain mouse wheel does over the canvas. Ctrl+wheel always zooms,
// whichever is chosen, so zooming is never more than a modifier away.
enum class WheelAction { Zoom = 0, Scroll = 1, StepFrames = 2 };
WheelAction wheelAction();
void setWheelAction(WheelAction action);

// Shape fill opacity on the canvas, in percent.
int fillOpacityPercent();
void setFillOpacityPercent(int percent);

// Colour shapes by instance rather than by class.
bool colorByInstance();
void setColorByInstance(bool on);

bool crosshairVisible();
void setCrosshairVisible(bool visible);

// Memory for decoded frames kept for quick stepping back and forth.
int frameCacheMegabytes();
void setFrameCacheMegabytes(int megabytes);
inline constexpr int kMinFrameCacheMb = 64;
inline constexpr int kMaxFrameCacheMb = 16384;

// ---- window ---------------------------------------------------------------
bool restoreLayoutOnStart();
void setRestoreLayoutOnStart(bool restore);

// ---- detection defaults ---------------------------------------------------
//
// Seed values for YoloDetector::Options. Defaults match the struct's own
// initialisers, so leaving preferences untouched changes nothing.
double detectorConfidence();
void setDetectorConfidence(double value);

double detectorNmsThreshold();
// Large photos also part by part, for small objects.
bool detectorInParts();
void setDetectorInParts(bool inParts);
void setDetectorNmsThreshold(double value);

} // namespace AppSettings

#endif // APPSETTINGS_H
