#ifndef BRANDING_H
#define BRANDING_H

#include <QColor>
#include <QIcon>
#include <QPixmap>

// The PicAnnotate logo: the letter P drawn as an annotation polygon, teal on a
// transparent background. Everything here is rendered from the SVGs under
// resources/brand, choosing the variant drawn for the target pixel size:
// below 25 px the small one (two handles, heavier strokes), up to 48 px the
// medium one (four handles), above that the full mark with all seven.
namespace Branding {

QColor teal();

// Window, taskbar and dialog icon, with a pixmap for every common icon size.
QIcon appIcon();

// The mark alone, `logicalSize` square, for a screen of `devicePixelRatio`.
QPixmap logo(int logicalSize, qreal devicePixelRatio = 1.0);

// The mark followed by the name, "Pic" in `textColor` and "Annotate" in teal,
// `logicalHeight` tall.
QPixmap wordmark(int logicalHeight, const QColor &textColor, qreal devicePixelRatio = 1.0);

// Startup splash: a rounded dark card with the wordmark, tagline and version.
// Corners are transparent, so show it with a translucent background.
QPixmap splash(qreal devicePixelRatio = 1.0);

QString tagline();
QString version();

} // namespace Branding

#endif // BRANDING_H
