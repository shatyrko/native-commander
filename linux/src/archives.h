#pragma once

#include <native_commander.h>

#include <QByteArray>
#include <QList>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

/// Archives as the core sees them: files that open like folders. Nothing can be changed in there,
/// and a single file has to be taken out before anybody can read it.
namespace Archives {

/// Whether a file with this name opens like a folder. Does not ask the disk.
bool isName(const QByteArray &name);
/// Documents and programs that are archives inside. They open like a folder only when the person
/// asks for it.
bool mayBeArchive(const QString &name);
/// The archive that this path leads into, or to; empty for an ordinary folder. Asks the disk.
QByteArray of(const QByteArray &path);
/// Whether `path` is something in this archive. An empty archive contains nothing.
bool contains(const QByteArray &archive, const QByteArray &path);
/// Whether the path leads to something in an archive. Asks the disk.
bool isInside(const QByteArray &path);
/// The beginning of a path that has the name of an archive, or nothing. Does not ask the disk.
QByteArray namedIn(const QByteArray &path);
/// Whether one file can be read without unpacking all that is before it.
bool isQuick(const QByteArray &archive);

/// How far the reading of an archive that is being opened has come, from 0 to 1.
std::optional<double> progress(const QByteArray &path);
/// Nobody wants to see it any more.
void stopReading(const QByteArray &path);

/// Set to false to give up something that takes long.
using GoOn = std::shared_ptr<std::atomic<bool>>;

/// Tries a password on a thread of its own. `done` gets nothing if it fits, and the reason if not.
void unlock(QObject *context, const QByteArray &path, const QString &password,
            std::function<void(const QString &problem)> done);

struct Taken {
    QByteArray file; ///< Empty if it did not work.
    NcErrorCode code = NC_OK;
    QString problem;
};
/// A copy of one file, which cannot be written to. It stays until the program ends. May take long;
/// call it on a background thread.
Taken takeOut(const QByteArray &path, quint64 largest, const GoOn &goOn = {});
/// The same, but the copy belongs to the caller, who deletes it.
Taken takeOutForMyself(const QByteArray &path, quint64 largest, const GoOn &goOn = {});

/// Where `giveOut` puts copies for other programs. Ordinary files need none and keep their paths.
QList<QByteArray> placesOutside(const QList<QByteArray> &paths);
/// Files and folders out of one or several archives, complete or not at all. Takes long; call it on
/// a background thread. `Taken::file` stays empty.
Taken giveOut(const QList<QByteArray> &paths, quint64 largest, const GoOn &goOn);

/// Removes the copies that a program has left behind that did not end well.
void removeOldCopies();
/// Removes the copies of this program. Those that were given to another program may still be open
/// there, so they stay until the next start.
void removeCopies();
void keepCopies();

} // namespace Archives
