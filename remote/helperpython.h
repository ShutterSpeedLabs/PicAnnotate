#ifndef HELPERPYTHON_H
#define HELPERPYTHON_H

#include <QString>

// The Python of this computer that an environment for trainings can be made with. One is
// fetched where there is none (see HelperParts); it needs no administrator and changes
// nothing about the system's.
namespace HelperPython {

QString system();      // one that somebody has installed; empty when there is none
QString own();         // the fetched one; empty when there is none
QString ownFolder();   // where it goes

// New enough for all trainings, and able to make environments. Starts it once.
bool isEnough(const QString &python);
// The best there is, enough or not.
QString best();

} // namespace HelperPython

#endif // HELPERPYTHON_H
