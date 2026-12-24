#ifndef IMAGEADJUSTPANEL_H
#define IMAGEADJUSTPANEL_H

#include <QFrame>

class QCheckBox;
class QLabel;
class QSlider;

// A small panel floating over the canvas's top-right corner: brightness,
// contrast and gamma for viewing dark or washed-out footage (display only,
// for this session), plus shape fill opacity and colour-by-instance, which are
// remembered.
class ImageAdjustPanel : public QFrame
{
    Q_OBJECT
public:
    explicit ImageAdjustPanel(QWidget *parent = nullptr);

    double brightness() const;   // -1 .. 1, 0 = unchanged
    double contrast() const;     // -1 .. 1, 0 = unchanged
    double gamma() const;        // 0.2 .. 3, 1 = unchanged
    int fillOpacity() const;     // 0 .. 100 %
    bool colorByInstance() const;

    void setImageAdjustment(double brightness, double contrast, double gamma);
    void setFillOpacity(int percent);
    void setColorByInstance(bool on);

signals:
    void imageAdjustmentChanged(double brightness, double contrast, double gamma);
    void fillOpacityChanged(int percent);
    void colorByInstanceChanged(bool on);

private:
    void emitImageAdjustment();
    void updateValueLabels();

    QSlider *m_brightness;
    QSlider *m_contrast;
    QSlider *m_gamma;
    QSlider *m_fill;
    QLabel *m_brightnessValue;
    QLabel *m_contrastValue;
    QLabel *m_gammaValue;
    QLabel *m_fillValue;
    QCheckBox *m_instanceColors;
};

#endif // IMAGEADJUSTPANEL_H
