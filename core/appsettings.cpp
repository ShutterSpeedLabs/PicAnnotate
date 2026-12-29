#include "appsettings.h"

#include <QSettings>

#include <algorithm>

namespace {

const char *kAutoSaveEnabled = "ui/autoSaveEnabled";
const char *kAutoSaveMinutes = "ui/autoSaveIntervalMinutes";
const char *kKeepPredictions = "ai/keepPredictions";
const char *kShowShapes = "ui/showShapes";
const char *kShowShapeLabels = "ui/showShapeLabels";
const char *kShowKeypointNames = "ui/showKeypointNames";
const char *kRestoreLayout = "ui/restoreLayout";
const char *kWheelAction = "canvas/wheelAction";
const char *kClampShapes = "canvas/clampShapesToImage";
const char *kAskClass = "canvas/askClassAfterDrawing";
const char *kFrameCacheMb = "performance/frameCacheMegabytes";
const char *kFillOpacity = "canvas/fillOpacityPercent";
const char *kColorByInstance = "canvas/colorByInstance";
const char *kCrosshair = "canvas/crosshair";
const char *kDetectorConfidence = "ai/detectorConfidence";
const char *kDetectorNms = "ai/detectorNmsThreshold";
const char *kDetectorInParts = "ai/detectorInParts";

bool readBool(const char *key, bool fallback)
{
    QSettings settings;
    return settings.value(QLatin1String(key), fallback).toBool();
}

void writeBool(const char *key, bool value)
{
    QSettings settings;
    settings.setValue(QLatin1String(key), value);
}

// Clamped on read as well as on write: the settings file is user-editable, and
// an out-of-range value there should be ignored rather than obeyed.
double readClampedDouble(const char *key, double fallback, double lo, double hi)
{
    QSettings settings;
    bool ok = false;
    const double value = settings.value(QLatin1String(key), fallback).toDouble(&ok);
    if (!ok)
        return fallback;
    return std::clamp(value, lo, hi);
}

} // namespace

namespace AppSettings {

int fillOpacityPercent()
{
    QSettings settings;
    bool ok = false;
    const int value = settings.value(QLatin1String(kFillOpacity), 20).toInt(&ok);
    return ok ? std::clamp(value, 0, 100) : 20;
}

void setFillOpacityPercent(int percent)
{
    QSettings settings;
    settings.setValue(QLatin1String(kFillOpacity), std::clamp(percent, 0, 100));
}

bool colorByInstance()
{
    return readBool(kColorByInstance, false);
}

void setColorByInstance(bool on)
{
    writeBool(kColorByInstance, on);
}

bool crosshairVisible()
{
    return readBool(kCrosshair, false);
}

void setCrosshairVisible(bool visible)
{
    writeBool(kCrosshair, visible);
}

int frameCacheMegabytes()
{
    QSettings settings;
    bool ok = false;
    const int value = settings.value(QLatin1String(kFrameCacheMb), 512).toInt(&ok);
    return ok ? std::clamp(value, kMinFrameCacheMb, kMaxFrameCacheMb) : 512;
}

void setFrameCacheMegabytes(int megabytes)
{
    QSettings settings;
    settings.setValue(QLatin1String(kFrameCacheMb),
                      std::clamp(megabytes, kMinFrameCacheMb, kMaxFrameCacheMb));
}

bool askClassAfterDrawing()
{
    return readBool(kAskClass, false);
}

void setAskClassAfterDrawing(bool ask)
{
    writeBool(kAskClass, ask);
}

bool clampShapesToImage()
{
    return readBool(kClampShapes, true);
}

void setClampShapesToImage(bool clamp)
{
    writeBool(kClampShapes, clamp);
}

WheelAction wheelAction()
{
    QSettings settings;
    const int value = settings.value(QLatin1String(kWheelAction), 0).toInt();
    switch (value) {
    case static_cast<int>(WheelAction::Scroll):
        return WheelAction::Scroll;
    case static_cast<int>(WheelAction::StepFrames):
        return WheelAction::StepFrames;
    default:
        return WheelAction::Zoom;
    }
}

void setWheelAction(WheelAction action)
{
    QSettings settings;
    settings.setValue(QLatin1String(kWheelAction), static_cast<int>(action));
}

bool autoSaveEnabled()
{
    return readBool(kAutoSaveEnabled, true);
}

void setAutoSaveEnabled(bool enabled)
{
    writeBool(kAutoSaveEnabled, enabled);
}

bool keepPredictions()
{
    return readBool(kKeepPredictions, true);
}

void setKeepPredictions(bool keep)
{
    writeBool(kKeepPredictions, keep);
}

int autoSaveIntervalMinutes()
{
    QSettings settings;
    bool ok = false;
    const int value = settings.value(QLatin1String(kAutoSaveMinutes),
                                     kDefaultAutoSaveMinutes).toInt(&ok);
    if (!ok)
        return kDefaultAutoSaveMinutes;
    return std::clamp(value, kMinAutoSaveMinutes, kMaxAutoSaveMinutes);
}

void setAutoSaveIntervalMinutes(int minutes)
{
    QSettings settings;
    settings.setValue(QLatin1String(kAutoSaveMinutes),
                      std::clamp(minutes, kMinAutoSaveMinutes, kMaxAutoSaveMinutes));
}

bool showShapes()
{
    return readBool(kShowShapes, true);
}

void setShowShapes(bool show)
{
    writeBool(kShowShapes, show);
}

bool showShapeLabels()
{
    return readBool(kShowShapeLabels, true);
}

void setShowShapeLabels(bool show)
{
    writeBool(kShowShapeLabels, show);
}

bool showKeypointNames()
{
    return readBool(kShowKeypointNames, false);
}

void setShowKeypointNames(bool show)
{
    writeBool(kShowKeypointNames, show);
}

bool restoreLayoutOnStart()
{
    return readBool(kRestoreLayout, true);
}

void setRestoreLayoutOnStart(bool restore)
{
    writeBool(kRestoreLayout, restore);
}

double detectorConfidence()
{
    return readClampedDouble(kDetectorConfidence, 0.25, 0.01, 1.0);
}

void setDetectorConfidence(double value)
{
    QSettings settings;
    settings.setValue(QLatin1String(kDetectorConfidence), std::clamp(value, 0.01, 1.0));
}

bool detectorInParts()
{
    return readBool(kDetectorInParts, false);
}

void setDetectorInParts(bool inParts)
{
    writeBool(kDetectorInParts, inParts);
}

double detectorNmsThreshold()
{
    return readClampedDouble(kDetectorNms, 0.45, 0.01, 1.0);
}

void setDetectorNmsThreshold(double value)
{
    QSettings settings;
    settings.setValue(QLatin1String(kDetectorNms), std::clamp(value, 0.01, 1.0));
}

} // namespace AppSettings
