#ifndef MAINWINDOWACTIONS_H
#define MAINWINDOWACTIONS_H

#include <QKeySequence>
#include <QList>
#include <QString>

class ActionRegistry;
class QAction;

namespace Ui {
class PicAnnotate;
}

// Actions the main window creates in code rather than in the .ui file.
struct CodeActions
{
    QAction *undo = nullptr;
    QAction *redo = nullptr;
    QAction *selectTool = nullptr;
    QAction *playPause = nullptr;
    QAction *shortcuts = nullptr;
    QAction *selectAll = nullptr;
    QAction *copy = nullptr;
    QAction *paste = nullptr;
    QAction *duplicate = nullptr;
    QAction *repeatPrevious = nullptr;
    QAction *deleteSelected = nullptr;
    QAction *convertBoxPolygons = nullptr;
    QList<QAction *> classKeys;   // "Use class 1".."Use class 9"
    QList<QAction *> imageClassKeys;   // the same for classes of the whole image
    QAction *nextUnannotated = nullptr;
    QAction *previousUnannotated = nullptr;
    QAction *nextKeyframe = nullptr;
    QAction *previousKeyframe = nullptr;
    QAction *crosshair = nullptr;
    QAction *imageAdjust = nullptr;
    QAction *train = nullptr;
    QAction *compare = nullptr;
    QAction *ellipse = nullptr;
    QAction *brush = nullptr;
    QAction *eraser = nullptr;
    QAction *wand = nullptr;
    QList<QAction *> outlines;   // Join, Cut Out, Fill Holes, Simplify
    QList<QAction *> curate;     // Find Label Mistakes, Find Similar Images, Follow with SAM
    QAction *writeDrafts = nullptr;
    QAction *nextDraft = nullptr;
    QAction *acceptDrafts = nullptr;
    QAction *discardDrafts = nullptr;
    QAction *discardAllDrafts = nullptr;

    // Commands that say themselves where they belong and which keys they have.
    struct More
    {
        QAction *action = nullptr;
        QString category;
        QList<QKeySequence> keys;
        QString icon;
    };
    QList<More> more;
};

// The table of every main-window command: category, default shortcuts and
// icon. Kept out of picannotate.cpp so the defaults read as one list.
void registerMainWindowActions(ActionRegistry *registry, Ui::PicAnnotate *ui,
                               const CodeActions &extra);

#endif // MAINWINDOWACTIONS_H
