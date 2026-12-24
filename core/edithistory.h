#ifndef EDITHISTORY_H
#define EDITHISTORY_H

#include "frameannotations.h"

#include <QDateTime>
#include <QHash>
#include <QMap>
#include <QObject>
#include <QString>
#include <QVector>

class AnnotationController;
class Project;

// What was changed on each image, and when: more than undo, which ends with the program.
// Every change is kept with how the image was labelled after it, so that any of them can
// be brought back. It is written beside the project when that is saved.
class EditHistory : public QObject
{
    Q_OBJECT
public:
    enum class Who { Hand, Model, Agent };

    struct Entry
    {
        QDateTime when;
        Who who = Who::Hand;
        QString what;                // as in the undo menu
        FrameAnnotations before;
        FrameAnnotations after;
    };

    EditHistory(Project *project, AnnotationController *annotations, QObject *parent = nullptr);

    // Another project was opened, or this one has been saved for the first time. The
    // changes until now go along when it is the same project.
    void openProject(const QString &projectFile);
    // Writes what is new.
    bool projectSaved(const QString &projectFile, QString *error = nullptr);

    // While an agent changes something.
    void setAgentAtWork(bool atWork) { m_agent = atWork; }

    // The newest first.
    QVector<Entry> of(int frame) const;
    int newChanges() const { return int(m_new.size()); }

    static QString fileFor(const QString &projectFile);

    // What differs between two states, shape by shape.
    struct Difference
    {
        QVector<AnnoShape> gone;
        QVector<AnnoShape> come;
        QVector<AnnoShape> changed;      // as they are afterwards
        QVector<AnnoShape> changedFrom;  // and as they were
        bool others = false;             // texts, classes of the image, tags, marks
        bool isEmpty() const { return gone.isEmpty() && come.isEmpty() && changed.isEmpty() && !others; }
        QString summary() const;         // "2 added, 1 changed"
    };
    static Difference difference(const FrameAnnotations &before, const FrameAnnotations &after);

    static constexpr int kMostPerImage = 100;

signals:
    void changed(int frame);

private:
    void note();
    QString nameOf(int frame) const;

    struct Stored
    {
        QString image;
        Entry entry;
    };

    Project *m_project;
    AnnotationController *m_annotations;
    QMap<int, FrameAnnotations> m_last;
    QVector<Stored> m_new;       // not written yet
    QString m_projectFile;
    int m_index = 0;
    bool m_agent = false;
};

#endif // EDITHISTORY_H
