#include "branding.h"

#include "theme.h"

#include <QApplication>
#include <QCoreApplication>
#include <QFont>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QSvgRenderer>

#include <cmath>

#ifndef APP_VERSION
#define APP_VERSION "0.0.0-dev"
#endif

namespace {

QString variantFor(int pixelSize)
{
    if (pixelSize <= 24)
        return QStringLiteral(":/brand/picannotate-small.svg");
    if (pixelSize <= 48)
        return QStringLiteral(":/brand/picannotate-medium.svg");
    return QStringLiteral(":/brand/picannotate.svg");
}

QImage renderMark(int pixelSize)
{
    QImage image(pixelSize, pixelSize, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QSvgRenderer renderer(variantFor(pixelSize));
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    renderer.render(&painter, QRectF(0, 0, pixelSize, pixelSize));
    return image;
}

QFont wordmarkFont(qreal pixelSize)
{
    QFont font = QApplication::font();
    font.setPixelSize(std::max(1, int(std::lround(pixelSize))));
    font.setWeight(QFont::Bold);
    font.setLetterSpacing(QFont::PercentageSpacing, 98);
    return font;
}

} // namespace

namespace Branding {

QColor teal()
{
    return QColor(0x12, 0xA5, 0x94);
}

QString version()
{
    return QStringLiteral(APP_VERSION);
}

QString tagline()
{
    return QCoreApplication::translate("Branding",
                                       "Image and video annotation for detection, segmentation, "
                                       "keypoints and tracking");
}

QIcon appIcon()
{
    QIcon icon;
    for (int size : {16, 20, 24, 32, 40, 48, 64, 96, 128, 256})
        icon.addPixmap(QPixmap::fromImage(renderMark(size)));
    return icon;
}

QPixmap logo(int logicalSize, qreal devicePixelRatio)
{
    const int pixels = std::max(1, int(std::lround(logicalSize * devicePixelRatio)));
    QPixmap pixmap = QPixmap::fromImage(renderMark(pixels));
    pixmap.setDevicePixelRatio(devicePixelRatio);
    return pixmap;
}

QPixmap wordmark(int logicalHeight, const QColor &textColor, qreal devicePixelRatio)
{
    // The name is set at 60% of the mark's height, a sixth of it away from the mark.
    const QFont font = wordmarkFont(logicalHeight * 0.6);
    const QFontMetricsF metrics(font);
    const QString first = QStringLiteral("Pic");
    const QString second = QStringLiteral("Annotate");
    const qreal gap = logicalHeight * 0.16;
    const qreal textWidth = metrics.horizontalAdvance(first + second);
    const QSizeF logical(logicalHeight + gap + textWidth + 2, logicalHeight);

    QPixmap pixmap((logical * devicePixelRatio).toSize());
    pixmap.setDevicePixelRatio(devicePixelRatio);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.drawPixmap(QPointF(0, 0), logo(logicalHeight, devicePixelRatio));

    // Centre the capitals on the mark's bowl rather than on its full height:
    // the bowl sits in the upper two thirds, so the name lines up with it.
    painter.setFont(font);
    const qreal baseline = logicalHeight * 0.47 + metrics.capHeight() / 2.0;
    qreal x = logicalHeight + gap;
    painter.setPen(textColor);
    painter.drawText(QPointF(x, baseline), first);
    x += metrics.horizontalAdvance(first);
    painter.setPen(teal());
    painter.drawText(QPointF(x, baseline), second);
    return pixmap;
}

QPixmap splash(qreal devicePixelRatio)
{
    const QSize logical(520, 280);
    QPixmap pixmap(logical * devicePixelRatio);
    pixmap.setDevicePixelRatio(devicePixelRatio);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    QPainterPath card;
    card.addRoundedRect(QRectF(0.5, 0.5, logical.width() - 1, logical.height() - 1), 14, 14);
    painter.fillPath(card, Theme::Color::base());
    painter.setPen(QPen(Theme::Color::border(), 1));
    painter.drawPath(card);

    const QPixmap mark = wordmark(72, Theme::Color::text(), devicePixelRatio);
    const QSizeF markSize = mark.deviceIndependentSize();
    painter.drawPixmap(QPointF((logical.width() - markSize.width()) / 2.0, 70), mark);

    QFont small = QApplication::font();
    small.setPixelSize(13);
    painter.setFont(small);
    painter.setPen(Theme::Color::muted());
    painter.drawText(QRectF(24, 168, logical.width() - 48, 22), Qt::AlignCenter, tagline());
    painter.drawText(QRectF(24, logical.height() - 44, logical.width() - 48, 20), Qt::AlignCenter,
                     QCoreApplication::translate("Branding", "Version %1").arg(version()));
    return pixmap;
}

} // namespace Branding
