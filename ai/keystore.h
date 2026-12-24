#ifndef KEYSTORE_H
#define KEYSTORE_H

#include <QString>

// Keys for AI services, in the password store of the operating system: Windows' Credential
// Manager, the Mac's keychain, or the Secret Service of GNOME, KDE and KeePassXC. They are in
// no settings file, no project and no log. Where there is no store, a key is kept only until
// the program ends.
namespace KeyStore {

enum class Kept { InStore, UntilTheEnd, NotAtAll };

// An empty key takes it away.
Kept write(const QString &name, const QString &key, QString *error = nullptr);
QString read(const QString &name);

// "Windows Credential Manager", for a sentence.
QString storeName();
// Whether the system has one that can be used now.
bool isAvailable();

} // namespace KeyStore

#endif // KEYSTORE_H
