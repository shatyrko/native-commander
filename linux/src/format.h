#pragma once

#include <QByteArray>
#include <QMap>
#include <QString>

/// 1.2 KB, 34 bytes.
QString formatSize(quint64 bytes);
QString formatCount(qint64 count);
/// "1 file", "1,234 files".
QString formatFiles(quint64 count);

/// The date of a file in the format that the person chose in the settings.
QString formatDate(qint64 secondsSinceEpoch);
/// A format of QLocale; empty for the short format of the system.
void setDateFormat(const QString &format);
QString dateFormat();

/// "JPG image", "Folder"; by the name alone.
QString kindOf(const QString &name);

/// Paths are bytes. These work on them without asking the disk.
QByteArray joined(const QByteArray &folder, const QByteArray &name);
QByteArray parentOf(const QByteArray &path);
QByteArray nameOf(const QByteArray &path);
QString readable(const QByteArray &path);
/// With ~ for the home folder.
QString readableShort(const QByteArray &path);
/// The servers that are connected, by the folder in which the system shows each of them. If two
/// have the same name, one gets a number. These functions are only for the thread of the window.
void setServerNames(const QMap<QByteArray, QString> &names);
/// For one that has just been connected.
void addServerName(const QByteArray &root, const QString &name);
/// The folder of the server on which this is; empty if it is on none.
QByteArray serverRootOf(const QByteArray &path);
/// Nothing is above it: the top of the file system, or of a server.
bool isTop(const QByteArray &folder);
/// What people call a folder: Home, File System, the name of a server, or simply its name.
QString folderTitle(const QByteArray &folder);
/// Like readableShort, but on a server `attic:/films` instead of the long way to it.
QString shownPath(const QByteArray &path);
/// For a field in which a path can be changed; typedPath understands it.
QString editablePath(const QByteArray &path);
QByteArray homeFolder();
/// What a person typed: ~, ./x, a file:// address, or a path relative to `from`.
QByteArray typedPath(const QString &text, const QByteArray &from);
/// Whether two paths are on the same disk, so that moving between them is only a new name. Asks the
/// disk, but remembers the last answer.
bool onSameDisk(const QByteArray &one, const QByteArray &other);
