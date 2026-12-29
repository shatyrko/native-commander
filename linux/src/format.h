#pragma once

#include <QByteArray>
#include <QString>

/// 1.2 KB, 34 bytes.
QString formatSize(quint64 bytes);
QString formatCount(qint64 count);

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
QByteArray homeFolder();
/// What a person typed: ~, ./x, a file:// address, or a path relative to `from`.
QByteArray typedPath(const QString &text, const QByteArray &from);
/// Whether two paths are on the same disk, so that moving between them is only a new name. Asks the
/// disk, but remembers the last answer.
bool onSameDisk(const QByteArray &one, const QByteArray &other);
