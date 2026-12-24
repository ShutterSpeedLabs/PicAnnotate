#ifndef TESTPATHS_H
#define TESTPATHS_H

#include <QFileInfo>
#include <QString>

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

// Pictures of windows are kept only where PICANNOTATE_TEST_SHOTS names a folder.
inline QString shots()
{
    return qEnvironmentVariable("PICANNOTATE_TEST_SHOTS");
}

} // namespace TestPaths

#endif // TESTPATHS_H
