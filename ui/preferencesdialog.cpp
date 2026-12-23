#include "preferencesdialog.h"

#include "../ai/inferencetypes.h"
#include "../ai/modelmanager.h"
#include "../ai/onnxsession.h"
#include "../core/appsettings.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QSpinBox>
#include <QVBoxLayout>

PreferencesDialog::PreferencesDialog(QWidget *parent)
    : QDialog(parent)
    , m_autoSaveCheck(new QCheckBox(tr("Save automatically while annotating"), this))
    , m_autoSaveInterval(new QSpinBox(this))
    , m_showShapes(new QCheckBox(tr("Draw annotation shapes"), this))
    , m_showLabels(new QCheckBox(tr("Draw class names on shapes"), this))
    , m_showKeypointNames(new QCheckBox(tr("Draw keypoint names on skeletons"), this))
    , m_restoreLayout(new QCheckBox(tr("Restore window layout on start"), this))
    , m_wheelAction(new QComboBox(this))
    , m_clampShapes(new QCheckBox(tr("Keep shapes inside the image"), this))
    , m_askClass(new QCheckBox(tr("Ask for the class after drawing each shape"), this))
    , m_frameCache(new QSpinBox(this))
    , m_confidence(new QDoubleSpinBox(this))
    , m_nms(new QDoubleSpinBox(this))
    , m_provider(new QComboBox(this))
    , m_providerNote(new QLabel(this))
{
    setWindowTitle(tr("Preferences"));

    // --- autosave ------------------------------------------------------------
    auto *autoSaveBox = new QGroupBox(tr("Autosave"), this);
    auto *autoSaveForm = new QFormLayout(autoSaveBox);

    m_autoSaveInterval->setRange(AppSettings::kMinAutoSaveMinutes,
                                 AppSettings::kMaxAutoSaveMinutes);
    m_autoSaveInterval->setSuffix(tr(" min"));
    autoSaveForm->addRow(m_autoSaveCheck);
    autoSaveForm->addRow(tr("Every:"), m_autoSaveInterval);

    auto *autoSaveNote = new QLabel(
        tr("Autosaves are written beside the project (or to the application data "
           "folder for a project that has never been saved) and are offered back "
           "the next time the same source is opened. They never replace an "
           "explicit save."),
        autoSaveBox);
    autoSaveNote->setWordWrap(true);
    autoSaveForm->addRow(autoSaveNote);

    connect(m_autoSaveCheck, &QCheckBox::toggled, m_autoSaveInterval, &QWidget::setEnabled);

    // --- canvas --------------------------------------------------------------
    auto *canvasBox = new QGroupBox(tr("Canvas"), this);
    auto *canvasLayout = new QVBoxLayout(canvasBox);
    canvasLayout->addWidget(m_showShapes);
    canvasLayout->addWidget(m_showLabels);
    canvasLayout->addWidget(m_showKeypointNames);
    canvasLayout->addWidget(m_restoreLayout);
    m_clampShapes->setToolTip(tr("Drawing, moving, resizing and vertex drags stop at the "
                                 "image edge. Shapes already outside are left as they are."));
    canvasLayout->addWidget(m_clampShapes);
    m_askClass->setToolTip(tr("Opens a class list at the pointer after every new shape (type "
                              "to filter, Enter to accept, Escape to discard the shape). Off: "
                              "new shapes take the current class; keys 1-9 change it."));
    canvasLayout->addWidget(m_askClass);

    m_wheelAction->addItem(tr("Zoom at the pointer"),
                           static_cast<int>(AppSettings::WheelAction::Zoom));
    m_wheelAction->addItem(tr("Scroll the image (Ctrl+wheel zooms)"),
                           static_cast<int>(AppSettings::WheelAction::Scroll));
    m_wheelAction->addItem(tr("Previous / next frame (Ctrl+wheel zooms)"),
                           static_cast<int>(AppSettings::WheelAction::StepFrames));
    m_wheelAction->setToolTip(tr("Pan with Space+drag or the middle mouse button in every mode."));
    auto *wheelForm = new QFormLayout;
    wheelForm->addRow(tr("Mouse wheel:"), m_wheelAction);
    m_frameCache->setRange(AppSettings::kMinFrameCacheMb, AppSettings::kMaxFrameCacheMb);
    m_frameCache->setSingleStep(128);
    m_frameCache->setSuffix(tr(" MB"));
    m_frameCache->setToolTip(tr("Decoded frames kept in memory, so stepping back and forth does "
                                "not decode them again. A 1080p frame takes about 8 MB, a 4K "
                                "frame about 33 MB."));
    wheelForm->addRow(tr("Frame cache:"), m_frameCache);
    canvasLayout->addLayout(wheelForm);

    // --- detection -----------------------------------------------------------
    auto *detectionBox = new QGroupBox(tr("Detection defaults"), this);
    auto *detectionForm = new QFormLayout(detectionBox);

    for (QDoubleSpinBox *box : {m_confidence, m_nms}) {
        box->setRange(0.01, 1.0);
        box->setSingleStep(0.05);
        box->setDecimals(2);
    }
    detectionForm->addRow(tr("Confidence threshold:"), m_confidence);
    detectionForm->addRow(tr("NMS threshold:"), m_nms);

    for (ExecutionProvider provider : OnnxSession::builtInProviders())
        m_provider->addItem(executionProviderDisplayName(provider), static_cast<int>(provider));
    detectionForm->addRow(tr("Execution provider:"), m_provider);

    m_providerNote->setWordWrap(true);
    if (ModelManager::onnxRuntimeAvailable()) {
        m_providerNote->setText(
            OnnxSession::builtInProviders().contains(ExecutionProvider::Cuda)
                ? tr("Where the built-in models run. If the NVIDIA card cannot be used, they run "
                     "on the processor and say so when they load.")
                : tr("Applies to SAM, CLIP and the text reader; YOLO runs on the processor. If the "
                     "graphics card cannot be used, they do too."));
    } else {
        // Saying so here rather than silently offering a choice that does nothing.
        m_providerNote->setText(
            tr("This build has no ONNX Runtime, so SAM and CLIP are unavailable and "
               "this setting has no effect. YOLO detection runs through OpenCV and "
               "is unaffected."));
        m_provider->setEnabled(false);
    }
    detectionForm->addRow(m_providerNote);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &PreferencesDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(autoSaveBox);
    layout->addWidget(canvasBox);
    layout->addWidget(detectionBox);
    layout->addStretch();
    layout->addWidget(buttons);

    load();
}

void PreferencesDialog::load()
{
    m_autoSaveCheck->setChecked(AppSettings::autoSaveEnabled());
    m_autoSaveInterval->setValue(AppSettings::autoSaveIntervalMinutes());
    m_autoSaveInterval->setEnabled(m_autoSaveCheck->isChecked());

    m_showShapes->setChecked(AppSettings::showShapes());
    m_showLabels->setChecked(AppSettings::showShapeLabels());
    m_showKeypointNames->setChecked(AppSettings::showKeypointNames());
    m_restoreLayout->setChecked(AppSettings::restoreLayoutOnStart());
    m_clampShapes->setChecked(AppSettings::clampShapesToImage());
    m_askClass->setChecked(AppSettings::askClassAfterDrawing());
    m_frameCache->setValue(AppSettings::frameCacheMegabytes());
    const int wheelIndex = m_wheelAction->findData(static_cast<int>(AppSettings::wheelAction()));
    m_wheelAction->setCurrentIndex(wheelIndex >= 0 ? wheelIndex : 0);

    m_confidence->setValue(AppSettings::detectorConfidence());
    m_nms->setValue(AppSettings::detectorNmsThreshold());

    const ExecutionProvider provider = ModelManager::instance().preferredProvider();
    const int index = m_provider->findData(static_cast<int>(provider));
    if (index >= 0)
        m_provider->setCurrentIndex(index);
}

void PreferencesDialog::accept()
{
    AppSettings::setAutoSaveEnabled(m_autoSaveCheck->isChecked());
    AppSettings::setAutoSaveIntervalMinutes(m_autoSaveInterval->value());

    AppSettings::setShowShapes(m_showShapes->isChecked());
    AppSettings::setShowShapeLabels(m_showLabels->isChecked());
    AppSettings::setShowKeypointNames(m_showKeypointNames->isChecked());
    AppSettings::setRestoreLayoutOnStart(m_restoreLayout->isChecked());
    AppSettings::setClampShapesToImage(m_clampShapes->isChecked());
    AppSettings::setAskClassAfterDrawing(m_askClass->isChecked());
    AppSettings::setFrameCacheMegabytes(m_frameCache->value());
    AppSettings::setWheelAction(
        static_cast<AppSettings::WheelAction>(m_wheelAction->currentData().toInt()));

    AppSettings::setDetectorConfidence(m_confidence->value());
    AppSettings::setDetectorNmsThreshold(m_nms->value());

    if (m_provider->isEnabled()) {
        ModelManager::instance().setPreferredProvider(
            static_cast<ExecutionProvider>(m_provider->currentData().toInt()));
    }

    QDialog::accept();
}
