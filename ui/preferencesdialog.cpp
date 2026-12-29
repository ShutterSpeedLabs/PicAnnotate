#include "preferencesdialog.h"
#include "runonwidget.h"

#include "../ai/modelmanager.h"
#include "../core/appsettings.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QLabel>
#include <QScreen>
#include <QScrollArea>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>

PreferencesDialog::PreferencesDialog(QWidget *parent)
    : QDialog(parent)
    , m_autoSaveCheck(new QCheckBox(tr("Save automatically while annotating"), this))
    , m_autoSaveInterval(new QSpinBox(this))
    , m_keepPredictions(new QCheckBox(tr("Save predictions in the project file"), this))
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
    , m_inParts(new QCheckBox(tr("Look at large photos in parts"), this))
    , m_runOn(new RunOnWidget(this))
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
        tr("A project that you have saved once is saved again by itself. How it was "
           "when you opened it stays beside it, in a file that ends in "
           "\".as-opened.json\". Work that was never saved is kept as a recovery "
           "copy and offered the next time you open the same images; so is a "
           "project on another computer."),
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
    m_inParts->setToolTip(tr("Finds small objects in photos that are much larger than what the model sees. Takes 3 to 10 times as long; "
                             "other photos are not affected."));
    detectionForm->addRow(m_inParts);
    m_keepPredictions->setToolTip(tr("What models found and you have not accepted yet is there again when you open the "
                                     "project. Exports never contain it."));
    detectionForm->addRow(m_keepPredictions);


    // Of its own, over the whole width: it has something to tell.
    auto *runBox = new QGroupBox(tr("Run models on"), this);
    auto *runLayout = new QVBoxLayout(runBox);
    runLayout->addWidget(m_runOn);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &PreferencesDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *content = new QWidget(this);
    auto *boxes = new QVBoxLayout(content);
    boxes->setContentsMargins(0, 0, 0, 0);
    for (QGroupBox *box : {autoSaveBox, canvasBox, detectionBox, runBox})
        boxes->addWidget(box);
    boxes->addStretch();
    // On a low screen the buttons must stay in reach.
    auto *area = new QScrollArea(this);
    area->setWidget(content);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(area);
    layout->addWidget(buttons);
    const int wide = std::max(520, content->sizeHint().width() + 40);
    content->layout()->activate();
    const int high = content->layout()->totalHeightForWidth(wide - 40) + buttons->sizeHint().height() + 50;
    const QScreen *screen = parent ? parent->screen() : QGuiApplication::primaryScreen();
    resize(wide, std::min(high, screen ? int(0.9 * screen->availableGeometry().height()) : high));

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
    m_inParts->setChecked(AppSettings::detectorInParts());
    m_keepPredictions->setChecked(AppSettings::keepPredictions());

    m_runOn->setChoice(ModelManager::instance().providerChoice());
}

void PreferencesDialog::accept()
{
    AppSettings::setAutoSaveEnabled(m_autoSaveCheck->isChecked());
    AppSettings::setAutoSaveIntervalMinutes(m_autoSaveInterval->value());
    AppSettings::setKeepPredictions(m_keepPredictions->isChecked());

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
    AppSettings::setDetectorInParts(m_inParts->isChecked());

    if (m_runOn->choice() != ModelManager::instance().providerChoice())
        ModelManager::instance().setProviderChoice(m_runOn->choice());

    QDialog::accept();
}
