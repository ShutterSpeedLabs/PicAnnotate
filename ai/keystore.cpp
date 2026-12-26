#include "keystore.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHash>
#include <QMutex>

#include <optional>

#if defined(Q_OS_WIN)
#include <windows.h>
#include <wincred.h>
#elif defined(Q_OS_MACOS)
#include <Security/Security.h>
#elif defined(PICANNOTATE_WITH_DBUS)
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QDBusVariant>
#include <QEventLoop>
#include <QTimer>
#endif

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("KeyStore", text);
}

// Those that have no store, and those read already: a keychain may ask each time.
QMutex s_mutex;
QHash<QString, QString> s_here;
// When no key was found. That is remembered for a moment only: the store may have been locked, and its
// question closed. But the images of a run that come one after the other do not ask it again.
QHash<QString, QElapsedTimer> s_none;

// "PicAnnotate/openai"
QString entryName(const QString &name)
{
    return QStringLiteral("PicAnnotate/") + name;
}

#if defined(Q_OS_WIN)

QString problem()
{
    return qt_error_string(int(GetLastError()));
}

std::optional<QString> readStore(const QString &name)
{
    PCREDENTIALW found = nullptr;
    if (!CredReadW(reinterpret_cast<LPCWSTR>(entryName(name).utf16()), CRED_TYPE_GENERIC, 0, &found))
        return std::nullopt;
    const QString key = QString::fromUtf8(reinterpret_cast<const char *>(found->CredentialBlob), qsizetype(found->CredentialBlobSize));
    CredFree(found);
    return key;
}

bool writeStore(const QString &name, const QString &key, QString *error)
{
    const QString entry = entryName(name);
    if (key.isEmpty()) {
        if (CredDeleteW(reinterpret_cast<LPCWSTR>(entry.utf16()), CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND)
            return true;
        *error = problem();
        return false;
    }
    QByteArray bytes = key.toUtf8();
    QString user = QStringLiteral("PicAnnotate");
    CREDENTIALW credential = {};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<LPWSTR>(reinterpret_cast<LPCWSTR>(entry.utf16()));
    credential.UserName = const_cast<LPWSTR>(reinterpret_cast<LPCWSTR>(user.utf16()));
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(bytes.data());
    credential.CredentialBlobSize = DWORD(bytes.size());
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    const bool ok = CredWriteW(&credential, 0);
    if (!ok)
        *error = problem();
    SecureZeroMemory(bytes.data(), size_t(bytes.size()));
    return ok;
}

bool storeWorks()
{
    return true;
}

#elif defined(Q_OS_MACOS)

CFMutableDictionaryRef query(const QString &name)
{
    CFMutableDictionaryRef wanted = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFStringRef service = QStringLiteral("PicAnnotate").toCFString(), account = name.toCFString();
    CFDictionarySetValue(wanted, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(wanted, kSecAttrService, service);
    CFDictionarySetValue(wanted, kSecAttrAccount, account);
    CFRelease(service);
    CFRelease(account);
    return wanted;
}

QString problem(OSStatus status)
{
    CFStringRef text = SecCopyErrorMessageString(status, nullptr);
    const QString said = text ? QString::fromCFString(text) : QString::number(status);
    if (text)
        CFRelease(text);
    return said;
}

std::optional<QString> readStore(const QString &name)
{
    CFMutableDictionaryRef wanted = query(name);
    CFDictionarySetValue(wanted, kSecReturnData, kCFBooleanTrue);
    CFDictionarySetValue(wanted, kSecMatchLimit, kSecMatchLimitOne);
    CFTypeRef found = nullptr;
    const OSStatus status = SecItemCopyMatching(wanted, &found);
    CFRelease(wanted);
    if (status != errSecSuccess || !found)
        return std::nullopt;
    const QString key = QString::fromUtf8(QByteArray::fromCFData(static_cast<CFDataRef>(found)));
    CFRelease(found);
    return key;
}

bool writeStore(const QString &name, const QString &key, QString *error)
{
    CFMutableDictionaryRef wanted = query(name);
    OSStatus status = SecItemDelete(wanted);
    if (key.isEmpty()) {
        CFRelease(wanted);
        if (status == errSecSuccess || status == errSecItemNotFound)
            return true;
        *error = problem(status);
        return false;
    }
    CFDataRef data = key.toUtf8().toCFData();
    CFDictionarySetValue(wanted, kSecValueData, data);
    status = SecItemAdd(wanted, nullptr);
    CFRelease(data);
    CFRelease(wanted);
    if (status != errSecSuccess)
        *error = problem(status);
    return status == errSecSuccess;
}

bool storeWorks()
{
    return true;
}

#elif defined(PICANNOTATE_WITH_DBUS)

// org.freedesktop.secrets, as GNOME Keyring, KWallet and KeePassXC offer it.
struct Secret
{
    QDBusObjectPath session;
    QByteArray parameters;
    QByteArray value;
    QString type = QStringLiteral("text/plain; charset=utf8");
};
using Attributes = QMap<QString, QString>;

QDBusArgument &operator<<(QDBusArgument &to, const Secret &one)
{
    to.beginStructure();
    to << one.session << one.parameters << one.value << one.type;
    to.endStructure();
    return to;
}
const QDBusArgument &operator>>(const QDBusArgument &from, Secret &one)
{
    from.beginStructure();
    from >> one.session >> one.parameters >> one.value >> one.type;
    from.endStructure();
    return from;
}

const QString kService = QStringLiteral("org.freedesktop.secrets");
const QString kRoot = QStringLiteral("/org/freedesktop/secrets");

QDBusMessage call(const QString &path, const char *interface, const char *method, const QVariantList &arguments)
{
    QDBusMessage message = QDBusMessage::createMethodCall(kService, path, QStringLiteral("org.freedesktop.Secret.") + QLatin1String(interface), QLatin1String(method));
    message.setArguments(arguments);
    return QDBusConnection::sessionBus().call(message, QDBus::Block, 5000);
}

// Hears when the user has unlocked the store, or has not.
class Prompt : public QObject
{
    Q_OBJECT
public:
    // "/" stands for "nothing to ask".
    static bool go(const QString &path)
    {
        if (path == QLatin1String("/"))
            return true;
        Prompt prompt;
        QDBusConnection::sessionBus().connect(kService, path, QStringLiteral("org.freedesktop.Secret.Prompt"), QStringLiteral("Completed"), &prompt, SLOT(completed(bool,QDBusVariant)));
        QTimer::singleShot(120000, &prompt.m_loop, &QEventLoop::quit);
        if (call(path, "Prompt", "Prompt", {QString()}).type() == QDBusMessage::ErrorMessage)
            return false;
        prompt.m_loop.exec(QEventLoop::ExcludeUserInputEvents);
        return prompt.m_given;
    }

private slots:
    void completed(bool dismissed, const QDBusVariant &)
    {
        m_given = !dismissed;
        m_loop.quit();
    }

private:
    QEventLoop m_loop;
    bool m_given = false;
};

Attributes attributesOf(const QString &name)
{
    return {{QStringLiteral("application"), QStringLiteral("PicAnnotate")}, {QStringLiteral("service"), name}};
}

QDBusObjectPath openSession(QString *error)
{
    qDBusRegisterMetaType<Secret>();
    qDBusRegisterMetaType<Attributes>();
    const QDBusMessage reply = call(kRoot, "Service", "OpenSession", {QStringLiteral("plain"), QVariant::fromValue(QDBusVariant(QString()))});
    if (reply.type() == QDBusMessage::ErrorMessage || reply.arguments().size() < 2) {
        *error = reply.errorMessage();
        return QDBusObjectPath(QStringLiteral("/"));
    }
    return reply.arguments().at(1).value<QDBusObjectPath>();
}

bool unlock(const QList<QDBusObjectPath> &items)
{
    const QDBusMessage reply = call(kRoot, "Service", "Unlock", {QVariant::fromValue(items)});
    return reply.type() != QDBusMessage::ErrorMessage && reply.arguments().size() >= 2 && Prompt::go(reply.arguments().at(1).value<QDBusObjectPath>().path());
}

QList<QDBusObjectPath> itemsOf(const QString &name, QString *error)
{
    const QDBusMessage reply = call(kRoot, "Service", "SearchItems", {QVariant::fromValue(attributesOf(name))});
    if (reply.type() == QDBusMessage::ErrorMessage || reply.arguments().size() < 2) {
        *error = reply.errorMessage();
        return {};
    }
    QList<QDBusObjectPath> items = qdbus_cast<QList<QDBusObjectPath>>(reply.arguments().at(0));
    const QList<QDBusObjectPath> locked = qdbus_cast<QList<QDBusObjectPath>>(reply.arguments().at(1));
    if (!locked.isEmpty() && unlock(locked))
        items += locked;
    return items;
}

std::optional<QString> readStore(const QString &name)
{
    QString error;
    const QDBusObjectPath session = openSession(&error);
    if (session.path() == QLatin1String("/"))
        return std::nullopt;
    const QList<QDBusObjectPath> items = itemsOf(name, &error);
    if (items.isEmpty())
        return std::nullopt;
    const QDBusMessage reply = call(items.first().path(), "Item", "GetSecret", {QVariant::fromValue(session)});
    if (reply.type() == QDBusMessage::ErrorMessage || reply.arguments().isEmpty())
        return std::nullopt;
    return QString::fromUtf8(qdbus_cast<Secret>(reply.arguments().first()).value);
}

bool writeStore(const QString &name, const QString &key, QString *error)
{
    const QDBusObjectPath session = openSession(error);
    if (session.path() == QLatin1String("/"))
        return false;
    if (key.isEmpty()) {
        for (const QDBusObjectPath &item : itemsOf(name, error)) {
            const QDBusMessage reply = call(item.path(), "Item", "Delete", {});
            if (reply.type() == QDBusMessage::ErrorMessage || !Prompt::go(reply.arguments().value(0).value<QDBusObjectPath>().path()))
                return false;
        }
        return true;
    }
    const QString home = kRoot + QStringLiteral("/aliases/default");
    unlock({QDBusObjectPath(home)});
    const QVariantMap properties{{QStringLiteral("org.freedesktop.Secret.Item.Label"), entryName(name)},
                                 {QStringLiteral("org.freedesktop.Secret.Item.Attributes"), QVariant::fromValue(attributesOf(name))}};
    Secret secret;
    secret.session = session;
    secret.value = key.toUtf8();
    const QDBusMessage reply = call(home, "Collection", "CreateItem", {properties, QVariant::fromValue(secret), true});
    if (reply.type() == QDBusMessage::ErrorMessage || reply.arguments().size() < 2) {
        *error = reply.errorMessage();
        return false;
    }
    if (!Prompt::go(reply.arguments().at(1).value<QDBusObjectPath>().path())) {
        *error = tr("The password store was not unlocked.");
        return false;
    }
    return true;
}

bool storeWorks()
{
    QString error;
    return QDBusConnection::sessionBus().isConnected() && openSession(&error).path() != QLatin1String("/");
}

#else

std::optional<QString> readStore(const QString &)
{
    return std::nullopt;
}

bool writeStore(const QString &, const QString &key, QString *error)
{
    *error = tr("This system has no password store.");
    return key.isEmpty();
}

bool storeWorks()
{
    return false;
}

#endif

} // namespace

#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS) && defined(PICANNOTATE_WITH_DBUS)
#include "keystore.moc"
#endif

std::function<QString(const QString &name)> KeyStore::s_instead;
int KeyStore::s_noneMs = 10000;

KeyStore::Kept KeyStore::write(const QString &name, const QString &key, QString *error)
{
    QString why;
    const bool stored = writeStore(name, key, &why);
    if (error)
        *error = stored ? QString() : why;
    const QMutexLocker lock(&s_mutex);
    if (key.isEmpty())
        s_here.remove(name);
    else
        s_here.insert(name, key);
    return stored ? Kept::InStore : key.isEmpty() ? Kept::NotAtAll : Kept::UntilTheEnd;
}

QString KeyStore::read(const QString &name)
{
    {
        const QMutexLocker lock(&s_mutex);
        const auto known = s_here.constFind(name);
        if (known != s_here.constEnd())
            return known.value();
        const auto none = s_none.constFind(name);
        if (none != s_none.constEnd() && none->elapsed() < s_noneMs)
            return QString();
    }
    const QString key = s_instead ? s_instead(name) : readStore(name).value_or(QString());
    const QMutexLocker lock(&s_mutex);
    if (key.isEmpty())
        s_none[name].start();
    else
        s_here.insert(name, key);
    return key;
}

QString KeyStore::storeName()
{
#if defined(Q_OS_WIN)
    return tr("Windows Credential Manager");
#elif defined(Q_OS_MACOS)
    return tr("your Mac's keychain");
#else
    return tr("your desktop's password store");
#endif
}

bool KeyStore::isAvailable()
{
    return storeWorks();
}
