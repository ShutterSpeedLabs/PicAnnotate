#include "mainwindowactions.h"
#include "ui_picannotate.h"

#include "ui/actionregistry.h"

#include <QAction>
#include <QCoreApplication>

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("MainWindowActions", text);
}

QKeySequence key(QKeyCombination combination)
{
    return QKeySequence(combination);
}

QKeySequence key(Qt::Key k)
{
    return QKeySequence(k);
}

} // namespace

void registerMainWindowActions(ActionRegistry *r, Ui::PicAnnotate *ui, const CodeActions &extra)
{
    const QString file = tr("File");
    r->add(ui->actionOpen_Project, file, {key(Qt::CTRL | Qt::Key_O)}, QStringLiteral("folder-open"));
    r->add(ui->actionOpen_Folder, file, {key(Qt::CTRL | Qt::SHIFT | Qt::Key_O)},
           QStringLiteral("folder"));
    r->add(ui->actionOpen_Image, file, {}, QStringLiteral("image"));
    r->add(ui->actionOpen_Video, file, {}, QStringLiteral("video"));
    r->add(ui->actionOpen_Annotation, file, {});
    r->add(ui->actionSave, file, {key(Qt::CTRL | Qt::Key_S)}, QStringLiteral("save"));
    r->add(ui->actionSave_As, file, {key(Qt::CTRL | Qt::SHIFT | Qt::Key_S)});
    r->add(ui->actionSave_Directory, file, {});
    r->add(ui->actionCreate_Dataset, file, {});
    r->add(ui->actionImport_Dataset, file, {});
    r->add(ui->actionCheck_Dataset, file, {});
    r->add(ui->actionExport_Dataset, file, {key(Qt::CTRL | Qt::SHIFT | Qt::Key_E)},
           QStringLiteral("package"));
    r->add(ui->actionExit, file, {key(Qt::CTRL | Qt::Key_Q)});

    const QString edit = tr("Edit");
    // Undo/redo text changes with the stack ("Undo Add polygon"), so Qt's own
    // text tooltip is kept rather than a fixed one.
    r->add(extra.undo, edit, {QKeySequence(QKeySequence::Undo)}, QStringLiteral("undo-2"), false);
    r->add(extra.redo, edit, {key(Qt::CTRL | Qt::Key_Y), key(Qt::CTRL | Qt::SHIFT | Qt::Key_Z)},
           QStringLiteral("redo-2"), false);
    r->add(ui->actionEdit_Label, edit, {key(Qt::CTRL | Qt::Key_E), key(Qt::Key_F2)});
    r->add(extra.selectAll, edit, {QKeySequence(QKeySequence::SelectAll)});
    r->add(extra.copy, edit, {QKeySequence(QKeySequence::Copy)}, QStringLiteral("copy"));
    r->add(extra.paste, edit, {QKeySequence(QKeySequence::Paste)}, QStringLiteral("clipboard-paste"));
    r->add(extra.duplicate, edit, {key(Qt::CTRL | Qt::Key_D)});
    r->add(extra.repeatPrevious, edit, {key(Qt::CTRL | Qt::Key_R)});
    r->add(extra.deleteSelected, edit, {key(Qt::Key_Delete)});
    r->add(extra.convertBoxPolygons, edit, {});
    for (QAction *action : extra.outlines)
        r->add(action, edit, {});
    r->add(ui->actionClear_Frame_Annotations, edit, {key(Qt::CTRL | Qt::SHIFT | Qt::Key_Delete)},
           QStringLiteral("trash-2"));
    r->add(ui->actionAuto_Save, edit, {});
    r->add(ui->actionPreferences, edit, {key(Qt::CTRL | Qt::Key_Comma)}, QStringLiteral("settings"));
    r->add(extra.shortcuts, edit, {});

    const QString tools = tr("Tools");
    r->add(extra.selectTool, tools, {key(Qt::Key_V)}, QStringLiteral("mouse-pointer-2"));
    r->add(ui->actionRectBox, tools, {key(Qt::Key_R)}, QStringLiteral("rectangle-horizontal"));
    r->add(ui->actionSquare, tools, {key(Qt::SHIFT | Qt::Key_R)}, QStringLiteral("square"));
    r->add(ui->actionPolygone, tools, {key(Qt::Key_P)}, QStringLiteral("pentagon"));
    r->add(extra.ellipse, tools, {key(Qt::Key_U)}, QStringLiteral("ellipse"));
    r->add(extra.brush, tools, {key(Qt::Key_B)}, QStringLiteral("brush"));
    r->add(extra.eraser, tools, {key(Qt::Key_E)}, QStringLiteral("eraser"));
    r->add(extra.wand, tools, {key(Qt::Key_W)}, QStringLiteral("wand"));
    r->add(ui->actionPolyline, tools, {key(Qt::Key_L)}, QStringLiteral("spline"));
    r->add(ui->actionKeypoint, tools, {key(Qt::Key_K)}, QStringLiteral("circle-dot"));
    r->add(ui->actionSketlton, tools, {key(Qt::Key_O)}, QStringLiteral("person-standing"));
    r->add(ui->actionSAM_Segment, tools, {key(Qt::Key_S)}, QStringLiteral("wand-sparkles"));
    r->add(ui->actionMark_Frame_Done, tools, {key(Qt::CTRL | Qt::Key_Return)},
           QStringLiteral("circle-check"));
    r->add(ui->actionBoxes_Complete, tools, {key(Qt::CTRL | Qt::SHIFT | Qt::Key_Return)});
    r->add(ui->actionTraining_Words, tools, {});
    r->add(ui->actionAll_Boxes_Complete, tools, {});

    const QString classes = tr("Classes");
    for (int i = 0; i < extra.classKeys.size(); ++i)
        r->add(extra.classKeys.at(i), classes, {key(Qt::Key(Qt::Key_1 + i))});
    for (int i = 0; i < extra.imageClassKeys.size(); ++i)
        r->add(extra.imageClassKeys.at(i), classes, {key(Qt::ALT | Qt::Key(Qt::Key_1 + i))});

    const QString navigate = tr("Navigate");
    r->add(ui->actionPrevious_Frame, navigate, {key(Qt::Key_A)}, QStringLiteral("chevron-left"));
    r->add(ui->actionNext_Frame, navigate, {key(Qt::Key_D)}, QStringLiteral("chevron-right"));
    // Space alone pans the canvas, so playback takes Ctrl+Space.
    r->add(extra.playPause, navigate, {key(Qt::CTRL | Qt::Key_Space)}, QStringLiteral("play"));
    r->add(extra.nextUnannotated, navigate, {key(Qt::SHIFT | Qt::Key_D)});
    r->add(extra.previousUnannotated, navigate, {key(Qt::SHIFT | Qt::Key_A)});
    r->add(extra.nextKeyframe, navigate, {key(Qt::CTRL | Qt::SHIFT | Qt::Key_D)});
    r->add(extra.previousKeyframe, navigate, {key(Qt::CTRL | Qt::SHIFT | Qt::Key_A)});

    const QString view = tr("View");
    r->add(ui->actionZoom_In, view, {key(Qt::CTRL | Qt::Key_Equal), key(Qt::CTRL | Qt::Key_Plus)},
           QStringLiteral("zoom-in"));
    r->add(ui->actionZoom_Out, view, {key(Qt::CTRL | Qt::Key_Minus)}, QStringLiteral("zoom-out"));
    r->add(ui->actionFit_Window, view, {key(Qt::Key_F), key(Qt::CTRL | Qt::Key_0)},
           QStringLiteral("maximize"));
    r->add(ui->actionActual_Size, view, {key(Qt::CTRL | Qt::Key_1)});
    r->add(ui->actionDisplay_RectBox, view, {key(Qt::Key_H)}, QStringLiteral("eye"));
    r->add(extra.crosshair, view, {key(Qt::Key_C)}, QStringLiteral("crosshair"));
    r->add(extra.imageAdjust, view, {key(Qt::CTRL | Qt::SHIFT | Qt::Key_B)}, QStringLiteral("sun"));
    r->add(ui->actionDisplay_Label, view, {});
    r->add(ui->actionShow_Keypoint_Names, view, {});
    r->add(ui->actionReset_Layout, view, {});

    const QString ai = tr("AI");
    r->add(ui->actionDetect_On_Frame, ai, {key(Qt::CTRL | Qt::Key_M)}, QStringLiteral("sparkles"));
    r->add(ui->actionDetect_On_All_Frames, ai, {key(Qt::CTRL | Qt::SHIFT | Qt::Key_M)});
    r->add(ui->actionClassify_Shape, ai, {key(Qt::CTRL | Qt::Key_K)});
    r->add(ui->actionClassify_Unlabelled, ai, {});
    r->add(ui->actionAccept_All_Predictions, ai, {});
    r->add(ui->actionClear_Predictions, ai, {});
    for (QAction *action : extra.curate)
        r->add(action, ai, {});
    r->add(extra.writeDrafts, ai, {key(Qt::CTRL | Qt::SHIFT | Qt::Key_T)});
    r->add(extra.nextDraft, ai, {key(Qt::Key_N)});
    r->add(extra.acceptDrafts, ai, {key(Qt::SHIFT | Qt::Key_Y)});
    r->add(extra.discardDrafts, ai, {});
    r->add(extra.discardAllDrafts, ai, {});
    r->add(extra.train, ai, {});
    r->add(extra.compare, ai, {});
    r->add(ui->actionModel_Manager, ai, {});

    for (const CodeActions::More &one : extra.more)
        r->add(one.action, one.category, one.keys, one.icon);
    r->add(ui->actionAbout, tr("Help"), {});

    r->applySaved();
}
