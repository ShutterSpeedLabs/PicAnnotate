#ifndef MAINWINDOWACTIONS_H
#define MAINWINDOWACTIONS_H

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
};

// The table of every main-window command: category, default shortcuts and
// icon. Kept out of picannotate.cpp so the defaults read as one list.
void registerMainWindowActions(ActionRegistry *registry, Ui::PicAnnotate *ui,
                               const CodeActions &extra);

#endif // MAINWINDOWACTIONS_H
