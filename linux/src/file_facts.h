#pragma once

#include <QByteArray>
#include <QString>

/// What the system knows about a file, without looking into it.
struct FileFacts {
    QByteArray path;
    bool exists = false;
    bool isFolder = false;
    bool isPacked = false; ///< In an archive, which knows less about it.
    QByteArray leadsTo;    ///< Where a link goes; empty if it is none.
    quint64 size = 0;
    /// Seconds since 1970, 0 if the disk does not say.
    qint64 created = 0;
    qint64 modified = 0;
    qint64 read = 0;
    QString owner;
    QString group;
    uint mode = 0; ///< The twelve bits of the permissions.
};

/// May take long on a slow disk; call it on a background thread.
FileFacts readFacts(const QByteArray &path);

/// "rw-r--r--"
QString permissionLetters(uint mode);
