#ifndef PLACECHOOSER_H
#define PLACECHOOSER_H

#include <QString>

class QLineEdit;

// A small menu at the end of a field for the address of a server: on this computer, or on
// one of the user's others, through the connection to it. Without any other computer the
// field stays as it is.
void offerComputers(QLineEdit *field, int port, const QString &path);

#endif // PLACECHOOSER_H
