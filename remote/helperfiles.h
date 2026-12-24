#ifndef HELPERFILES_H
#define HELPERFILES_H

#include "helper.h"

#include <QString>

// Takes in files in pieces: models that are only on the other computer, and the images and
// lists of a training. A file that came in part goes on where it stopped, and one that came
// whole is compared with its fingerprint before it gets its name.
class HelperFiles
{
public:
    static void answer(RemoteHelper *helper);

    // A path below a folder, and nothing else: no "..", no drive, no beginning at the root.
    static bool isBelow(const QString &relative);
    // Where the file with this fingerprint is kept for trainings.
    static QString storePath(const QString &sha256);
    static bool isSha256(const QString &text);

    // Models lie where a PicAnnotate that is used there has its own too. Which of them came
    // from here is written down, so that only those go when everything is taken away.
    static void noteBrought(const QStringList &paths);
    static QStringList brought();
};

#endif // HELPERFILES_H
