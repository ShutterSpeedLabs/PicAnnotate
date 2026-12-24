#ifndef IMAGEPAIRS_H
#define IMAGEPAIRS_H

#include "../core/annoshape.h"
#include "../core/screens.h"

#include <QHash>
#include <QImage>
#include <QPointF>
#include <QString>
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
    QHash<QString, int> m_frames;         // by the end of the name, small letters
    QHash<QString, QString> m_files;
    QHash<QString, QString> m_table;
    QString m_problem;
};

#endif // IMAGEPAIRS_H
