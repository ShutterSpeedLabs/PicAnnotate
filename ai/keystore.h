#ifndef KEYSTORE_H
#define KEYSTORE_H

#include <QString>

#include <functional>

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

// For tests: read in place of the system's store.
extern std::function<QString(const QString &name)> s_instead;
// Shorter in tests: how long it is remembered that no key was found.
extern int s_noneMs;

} // namespace KeyStore

#endif // KEYSTORE_H
