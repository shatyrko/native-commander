#include "disks.h"

#include "format.h"
#include "native_commander.h"

#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QFile>
#include <QStorageInfo>
#include <memory>

using namespace Qt::StringLiterals;

QList<DiskUser> usersOfDisk(const QByteArray &mounted) {
    const std::unique_ptr<NcHolders, decltype(&nc_holders_free)> found(
        nc_who_holds(reinterpret_cast<const uint8_t *>(mounted.constData()),
                     static_cast<size_t>(mounted.size())),
        nc_holders_free);
    QList<DiskUser> users;
    for (size_t i = 0; found && i < found->count; ++i) {
        const NcHolder &holder = found->holders[i];
        const auto text = [](const NcText &from) {
            return QByteArray(reinterpret_cast<const char *>(from.bytes),
                              static_cast<qsizetype>(from.length));
        };
        users.append({readable(text(holder.name)), text(holder.file),
                      static_cast<int>(holder.process_count),
                      static_cast<DiskUser::Whose>(holder.whose)});
    }
    return users;
}

namespace {

constexpr auto service = "org.freedesktop.UDisks2"_L1;
constexpr auto manager = "/org/freedesktop/UDisks2/Manager"_L1;
constexpr auto block = "org.freedesktop.UDisks2.Block"_L1;
constexpr auto fileSystem = "org.freedesktop.UDisks2.Filesystem"_L1;
constexpr auto drive = "org.freedesktop.UDisks2.Drive"_L1;

/// A slow stick may need long to store everything.
constexpr int patience = 60 * 60 * 1000;

QDBusMessage call(const QString &path, QLatin1StringView interface, QLatin1StringView method,
                  const QVariantList &arguments, int timeout = 30'000) {
    QDBusMessage message = QDBusMessage::createMethodCall(service, path, interface, method);
    message.setArguments(arguments);
    // The system may ask for a password.
    message.setInteractiveAuthorizationAllowed(true);
    return QDBusConnection::systemBus().call(message, QDBus::Block, timeout);
}

QVariant property(const QString &path, QLatin1StringView interface, QLatin1StringView name) {
    const QDBusMessage answer = call(path, "org.freedesktop.DBus.Properties"_L1, "Get"_L1,
                                     {QString(interface), QString(name)});
    if (answer.type() != QDBusMessage::ReplyMessage || answer.arguments().isEmpty())
        return {};
    return answer.arguments().constFirst().value<QDBusVariant>().variant();
}

/// Nothing if there is no such thing: UDisks says "/" then.
QString objectAt(const QString &path, QLatin1StringView interface, QLatin1StringView name) {
    const QString object = property(path, interface, name).value<QDBusObjectPath>().path();
    return object == "/"_L1 ? QString() : object;
}

QStringList objects(const QDBusMessage &answer) {
    QStringList paths;
    if (answer.type() == QDBusMessage::ReplyMessage && !answer.arguments().isEmpty())
        for (const QDBusObjectPath &path :
             qdbus_cast<QList<QDBusObjectPath>>(answer.arguments().constFirst()))
            paths << path.path();
    return paths;
}

/// A part of a disk, as UDisks sees it.
struct Part {
    QString object;
    /// What is around it if it is encrypted.
    QString locked;
    QString drive;
};

Part partOf(const QString &object) {
    Part part{object, objectAt(object, block, "CryptoBackingDevice"_L1), {}};
    part.drive = objectAt(part.locked.isEmpty() ? object : part.locked, block, "Drive"_L1);
    return part;
}

/// The folders at which a part can be seen now.
QByteArrayList foldersOf(const Part &part) {
    QByteArrayList folders;
    const QVariant found = property(part.object, fileSystem, "MountPoints"_L1);
    for (QByteArray folder : qdbus_cast<QByteArrayList>(found)) {
        while (folder.endsWith('\0'))
            folder.chop(1);
        folders << folder;
    }
    return folders;
}

bool saysInUse(const QDBusMessage &answer) {
    return answer.errorName() == "org.freedesktop.UDisks2.Error.DeviceBusy"_L1 ||
           answer.errorMessage().contains("target is busy"_L1);
}

} // namespace

Ejection ejectDisk(const QByteArray &mounted) {
    using Outcome = Ejection::Outcome;
    const auto failed = [](const QString &reason) { return Ejection{Outcome::Failed, reason, {}}; };
    const auto text = [](const char *words) { return QCoreApplication::translate("Disks", words); };

    if (!QDBusConnection::systemBus().isConnected())
        return failed(text("The service of the system for disks cannot be reached."));
    const QByteArray device = QStorageInfo(QFile::decodeName(mounted)).device();
    const QDBusMessage found =
        call(manager, "org.freedesktop.UDisks2.Manager"_L1, "ResolveDevice"_L1,
             {QVariantMap{{u"path"_s, QString::fromLocal8Bit(device)}}, QVariantMap()});
    if (found.type() == QDBusMessage::ErrorMessage)
        return failed(found.errorMessage());
    const QStringList known = objects(found);
    if (known.isEmpty())
        return failed(text("The system does not know a disk there that can be taken out."));

    // The part that was asked for comes first: if it is in use, nothing has changed yet.
    const Part wanted = partOf(known.constFirst());
    QList<Part> parts{wanted};
    if (!wanted.drive.isEmpty())
        for (const QString &object : objects(call(manager, "org.freedesktop.UDisks2.Manager"_L1,
                                                  "GetBlockDevices"_L1, {QVariantMap()})))
            if (object != wanted.object)
                if (const Part part = partOf(object);
                    part.drive == wanted.drive && !foldersOf(part).isEmpty())
                    parts << part;

    for (const Part &part : std::as_const(parts)) {
        const QByteArrayList folders = foldersOf(part);
        // One that is there in several places has to go from all of them.
        for (qsizetype i = 0; i < qMax<qsizetype>(1, folders.size()); ++i) {
            const QDBusMessage answer =
                call(part.object, fileSystem, "Unmount"_L1, {QVariantMap()}, patience);
            if (answer.type() != QDBusMessage::ErrorMessage ||
                answer.errorName() == "org.freedesktop.UDisks2.Error.NotMounted"_L1)
                continue;
            if (saysInUse(answer))
                return {Outcome::InUse, answer.errorMessage(),
                        folders.isEmpty() || folders.contains(mounted) ? mounted
                                                                       : folders.constFirst()};
            return failed(answer.errorMessage());
        }
        if (!part.locked.isEmpty())
            call(part.locked, "org.freedesktop.UDisks2.Encrypted"_L1, "Lock"_L1, {QVariantMap()});
    }

    // Everything is stored, and nothing can be written any more. If the rest does not work, it can
    // be taken out just as well, so nobody needs to hear of it.
    if (wanted.drive.isEmpty())
        call(wanted.object, "org.freedesktop.UDisks2.Loop"_L1, "Delete"_L1, {QVariantMap()});
    else if (property(wanted.drive, drive, "Ejectable"_L1).toBool())
        call(wanted.drive, drive, "Eject"_L1, {QVariantMap()}, patience);
    else if (property(wanted.drive, drive, "CanPowerOff"_L1).toBool())
        call(wanted.drive, drive, "PowerOff"_L1, {QVariantMap()}, patience);
    return {Outcome::Done, {}, {}};
}
