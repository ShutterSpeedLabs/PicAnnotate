#ifndef PROJECTVERSIONS_H
#define PROJECTVERSIONS_H

#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class Project;

// A project's labels, classes and settings under a name: what a model was trained on, or
// how it was before a large change. The images are not copied; a fingerprint of each tells
// later whether it is still the same.
struct ProjectVersion
{
    QString id;
    QString name;
    QString note;
    QDateTime when;
    int images = 0;
    int labelled = 0;
    int objects = 0;
};

// They lie beside the project, in "<its name>.versions".
namespace ProjectVersions {

using Progress = std::function<bool(int done, int total)>;

QString folderFor(const QString &projectFile);
QVector<ProjectVersion> list(const QString &projectFile);      // the newest first

// The project has to be saved once, for there to be a place. False with an empty `error`
// when it was stopped.
bool save(const Project &project, const QString &projectFile, const QString &name, const QString &note, ProjectVersion *made, QString *error, const Progress &progress = {});
// As a project of its own, on the images of `like`.
bool open(const QString &projectFile, const QString &id, const Project &like, Project *out, QString *error);
bool remove(const QString &projectFile, const QString &id);

// Images whose files are others now than when the version was made, or that are gone.
struct Changes
{
    QStringList changed;
    QStringList gone;
    int isNew = 0;
};
Changes compareImages(const Project &project, const QString &projectFile, const QString &id, const Progress &progress = {});

// Of the beginning, the middle and the end of a file and its length: enough to tell files
// apart, and quick for a hundred thousand of them.
QString fingerprint(const QString &path);

} // namespace ProjectVersions

#endif // PROJECTVERSIONS_H
