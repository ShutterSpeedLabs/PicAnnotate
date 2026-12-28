#ifndef PYTHONFINDER_H
#define PYTHONFINDER_H

#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <functional>
#include <optional>

// Finds the Pythons of this computer, wherever they lie: made by venv, by conda, or installed.
// It only reads names and small files and starts none of them, so it is quick and nothing of
// them can go wrong here. Everything in here may be called beside the window.
namespace PythonFinder {

struct Found
{
    enum class Kind {
        Venv, Conda,
        Installed,     // from python.org, a package of the system, or one that PicAnnotate fetched
        Program        // inside another program, such as Blender's
    };

    QString path;              // the program itself
    QString folder;            // of the environment
    Kind kind = Kind::Program;
    QString version;           // "3.14.10", or "3.14" where no more can be read
    QString torch;             // "2.15.0+cu134"; empty without PyTorch
    QStringList packages;      // of those that trainings need

    QStringList lacks(bool detectors) const;
    bool isNewEnough() const;  // for trainings: 3.11
};

// The packages of a training, by the names that Python knows them by.
QStringList needed(bool detectors);

// The Python in the folder of an environment, on any system and of either kind; empty for none.
QString pythonIn(const QString &folder);
// What `python` is; nothing when it is a stand-in, a template or not there. `isKnown`: somebody
// has installed it, so it does not belong to another program.
std::optional<Found> look(const QString &python, bool isKnown = false);

// Where they usually lie: the system's list, PATH, conda's own list, the usual folders, and two
// levels below each drive. Takes a moment. `installed` gets those that somebody has installed as
// such; one of the others may belong to a program.
QStringList known(QStringList *installed = nullptr);
// The fixed drives; not those of the network.
QStringList drives();
// Goes through all of `roots`. `told` gets where it is, from any thread. Ends early with `stop`.
QStringList search(const QStringList &roots, const std::atomic_bool &stop, const std::function<void(const QString &folder, int found)> &told = {});

// What it has to be started with: a conda environment on Windows finds its libraries by PATH.
QProcessEnvironment environment(const QString &python);

} // namespace PythonFinder

#endif // PYTHONFINDER_H
