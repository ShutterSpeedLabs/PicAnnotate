#ifndef TESTPATHS_H
#define TESTPATHS_H

#include <QDir>
#include <QFileInfo>
#include <QString>

#include <cstdio>
#include <cstdlib>

// Where the tests find their files, on every computer.
namespace TestPaths {

// The project's own folder, and files in it.
inline QString project(const QString &name = QString())
{
    return QStringLiteral(TEST_PROJECT_DIR) + (name.isEmpty() ? QString() : QLatin1Char('/') + name);
}

// Test data kept with the project.
inline QString data(const QString &name)
{
    return project(QStringLiteral("tests/data/") + name);
}

// The FLIR ADAS v2 dataset, for checks on real images. They are only read. The
// environment variable PICANNOTATE_FLIR says where it is; tests that need it are
// left out where it is missing.
inline QString flir(const QString &name = QString())
{
    const QString root = qEnvironmentVariable("PICANNOTATE_FLIR", QStringLiteral("D:/DataSet/FLIR_ADAS_v2"));
    return root + (name.isEmpty() ? QString() : QLatin1Char('/') + name);
}

// Whether a test program may write in a folder. Without a name, "/images" would be a folder in the
// root of the drive.
inline bool isFolderForTests(const QString &given)
{
    return !given.trimmed().isEmpty() && !QDir(given).isRoot();
}

inline QString folder(const QString &given)
{
    if (!isFolderForTests(given)) {
        std::printf("no folder to write in: \"%s\"\n", qPrintable(given));
        std::exit(2);
    }
    return given;
}

// Pictures of windows are kept only where PICANNOTATE_TEST_SHOTS names a folder.
inline QString shots()
{
    return qEnvironmentVariable("PICANNOTATE_TEST_SHOTS");
}

} // namespace TestPaths

#endif // TESTPATHS_H
