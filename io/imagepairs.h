#ifndef IMAGEPAIRS_H
#define IMAGEPAIRS_H

#include "framenames.h"

#include "../core/annoshape.h"
#include "../core/screens.h"

#include <QImage>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QTransform>
#include <QVector>

#include <functional>

class Project;

// Finds the image that belongs to one of the project: infrared beside visible, before
// beside after. It is another image of the project, or a file of another folder.
class ImagePairs
{
public:
    struct Partner
    {
        int frame = -1;          // in the project
        QString path;            // or a file elsewhere
        bool isValid() const { return frame >= 0 || !path.isEmpty(); }
    };

    ImagePairs(const Project &project, const PairRule &rule);

    Partner of(int frame) const;
    QImage imageOf(const Partner &partner) const;
    // How many of the images have one.
    int count() const;
    // Why none is found, for the user; empty when all is well.
    QString problem() const { return m_problem; }
    // Images that have no second one because several fit equally well by name and folder.
    int unclear() const;

    // From places on an image of size `from` to those on its partner of size `to`.
    static QTransform transformFor(const PairRule &rule, const QSize &from, const QSize &to);
    // The correction from places that were clicked on both, three or more: parts of width
    // and height. Empty when they lie on a line. `off`: how far the worst is beside it then.
    static QVector<double> correctionFrom(const QVector<QPointF> &here, const QVector<QPointF> &there, double *off);
    // Shapes moved over; those that would lie outside are left out.
    static QVector<AnnoShape> moved(const QVector<AnnoShape> &shapes, const QTransform &change, const QSize &to);

    // A project of its own for the other folder, with all labels moved over.
    static bool saveOther(const Project &project, const PairRule &rule, const QString &file, int *images, QString *error, const std::function<bool(int, int)> &progress = {});

private:
    const Project &m_project;
    PairRule m_rule;
    QString wantedFor(int frame) const;   // its path without the type; empty when there is none
    int find(int frame) const;            // in m_names

    FrameNames m_names;                   // of the frames, or of the files in the folder
    QStringList m_files;
    FrameNames m_table;                   // the first column, and the second
    QStringList m_partners;
    QString m_problem;
};

#endif // IMAGEPAIRS_H
