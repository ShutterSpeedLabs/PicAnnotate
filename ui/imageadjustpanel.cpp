#include "imageadjustpanel.h"

#include <QCheckBox>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QSlider>

#include <cmath>

namespace {

QSlider *makeSlider(int minimum, int maximum, int value, QWidget *parent)
{
    auto *slider = new QSlider(Qt::Horizontal, parent);
    slider->setRange(minimum, maximum);
    slider->setValue(value);
    slider->setMinimumWidth(120);
    return slider;
}

} // namespace

ImageAdjustPanel::ImageAdjustPanel(QWidget *parent)
    : QFrame(parent)
    , m_brightness(makeSlider(-100, 100, 0, this))
    , m_contrast(makeSlider(-100, 100, 0, this))
    , m_gamma(makeSlider(20, 300, 100, this))
    , m_fill(makeSlider(0, 100, 20, this))
    , m_brightnessValue(new QLabel(this))
    , m_contrastValue(new QLabel(this))
    , m_gammaValue(new QLabel(this))
    , m_fillValue(new QLabel(this))
    , m_instanceColors(new QCheckBox(tr("Colour by instance"), this))
{
    setObjectName(QStringLiteral("imageAdjustPanel"));
    setFrameShape(QFrame::StyledPanel);
    setAutoFillBackground(true);
    setStyleSheet(QStringLiteral("#imageAdjustPanel { background: rgba(22, 24, 29, 235); "
                                 "border: 1px solid #313742; border-radius: 8px; }"));
    m_instanceColors->setToolTip(tr("Give every shape (and every track) its own colour instead "
                                    "of its class colour, so neighbouring objects of one class "
                                    "stand apart."));

    auto *reset = new QPushButton(tr("Reset image"), this);
    reset->setToolTip(tr("Brightness, contrast and gamma back to normal"));

    auto *grid = new QGridLayout(this);
    grid->setContentsMargins(10, 8, 10, 8);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(4);
    int row = 0;
    const auto addRow = [&](const QString &name, QSlider *slider, QLabel *value) {
        grid->addWidget(new QLabel(name, this), row, 0);
        grid->addWidget(slider, row, 1);
        value->setMinimumWidth(34);
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(value, row, 2);
        ++row;
    };
    addRow(tr("Brightness"), m_brightness, m_brightnessValue);
    addRow(tr("Contrast"), m_contrast, m_contrastValue);
    addRow(tr("Gamma"), m_gamma, m_gammaValue);
    grid->addWidget(reset, row++, 1, 1, 2, Qt::AlignRight);
    addRow(tr("Fill"), m_fill, m_fillValue);
    grid->addWidget(m_instanceColors, row++, 0, 1, 3);

    for (QSlider *slider : {m_brightness, m_contrast, m_gamma}) {
        connect(slider, &QSlider::valueChanged, this, [this] {
            updateValueLabels();
            emitImageAdjustment();
        });
    }
    connect(m_fill, &QSlider::valueChanged, this, [this](int value) {
        updateValueLabels();
        emit fillOpacityChanged(value);
    });
    connect(m_instanceColors, &QCheckBox::toggled, this, &ImageAdjustPanel::colorByInstanceChanged);
    connect(reset, &QPushButton::clicked, this, [this] {
        const QSignalBlocker b1(m_brightness);
        const QSignalBlocker b2(m_contrast);
        const QSignalBlocker b3(m_gamma);
        m_brightness->setValue(0);
        m_contrast->setValue(0);
        m_gamma->setValue(100);
        updateValueLabels();
        emitImageAdjustment();
    });

    updateValueLabels();
    adjustSize();
}

double ImageAdjustPanel::brightness() const
{
    return m_brightness->value() / 100.0;
}

double ImageAdjustPanel::contrast() const
{
    return m_contrast->value() / 100.0;
}

double ImageAdjustPanel::gamma() const
{
    return m_gamma->value() / 100.0;
}

int ImageAdjustPanel::fillOpacity() const
{
    return m_fill->value();
}

bool ImageAdjustPanel::colorByInstance() const
{
    return m_instanceColors->isChecked();
}

void ImageAdjustPanel::setFillOpacity(int percent)
{
    const QSignalBlocker blocker(m_fill);
    m_fill->setValue(percent);
    updateValueLabels();
}

void ImageAdjustPanel::setColorByInstance(bool on)
{
    const QSignalBlocker blocker(m_instanceColors);
    m_instanceColors->setChecked(on);
}

void ImageAdjustPanel::setImageAdjustment(double brightness, double contrast, double gamma)
{
    // The sliders report each change themselves.
    m_brightness->setValue(qRound(brightness * 100.0));
    m_contrast->setValue(qRound(contrast * 100.0));
    m_gamma->setValue(qRound(gamma * 100.0));
}

void ImageAdjustPanel::emitImageAdjustment()
{
    emit imageAdjustmentChanged(brightness(), contrast(), gamma());
}

void ImageAdjustPanel::updateValueLabels()
{
    m_brightnessValue->setText(QString::number(m_brightness->value()));
    m_contrastValue->setText(QString::number(m_contrast->value()));
    m_gammaValue->setText(QString::number(gamma(), 'f', 2));
    m_fillValue->setText(QStringLiteral("%1%").arg(m_fill->value()));
}
