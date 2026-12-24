#ifndef DATASETCHANGE_H
#define DATASETCHANGE_H

#include "datasetsplit.h"

#include <QList>
#include <QPair>
#include <QString>
#include <QVariant>
#include <QVector>

class AnnotationController;
class Project;

// One change to many images or objects at once, as the windows that show the whole dataset
// make it. One step to undo.
struct DatasetChange
{
    enum class Kind {
        AddTag, RemoveTag,        // text
        LeaveOut, TakeBack,       // text: why
        GiveImageClass,           // label
        SetPart,                  // part; not on the undo stack, as it belongs to no image
        MarkEmpty,                // looked at, and nothing on it
        SetImageField,            // text: which; value
        SetClass,                 // of objects: label
        SetField,                 // of objects: text: which; value
        Remove,                   // objects; of a track only what it shows on that image
        RemoveTracks,             // the whole tracks of the objects
        CutAtEdge                 // what reaches beyond the image
    };

    Kind kind = Kind::AddTag;
    QList<int> frames;
    QVector<QPair<int, QString>> objects;   // frame, AnnoShape::ref()
    QString text;
    int label = -1;
    QVariant value;
    DatasetPart part = DatasetPart::Train;

    bool isAboutObjects() const { return kind >= Kind::SetClass; }

    // How many images or objects are now another way than before.
    int apply(Project *project, AnnotationController *annotations) const;
    // For the undo list and the status bar.
    QString describe() const;
};

#endif // DATASETCHANGE_H
