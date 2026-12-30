#pragma once

#include "archives.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

/// What an archive or a package says about itself. Texts that it does not have are empty.
struct Package {
    /// Something that lies directly in it.
    struct Part {
        QByteArray name;
        bool isFolder = false;
        quint64 files = 0;
        quint64 size = 0;
    };

    NcSort sort = NC_SORT_ARCHIVE;
    QString name;
    QString version;
    QString summary;
    QString description;
    QString maker;
    QString license;
    QString homepage;
    QString architecture;
    QStringList needs; ///< Other packages, or what an app may do on a phone.
    QList<Part> parts; ///< The largest first.
    QList<QByteArray> paths;
    quint64 installed = 0;
    quint64 files = 0;
    quint64 folders = 0;
    quint64 size = 0;
    bool isLocked = false; ///< Something in it needs a password.
    bool isCut = false;    ///< There is more that was not read.

    /// Whether files with this name are packages or archives. Does not ask the disk.
    static bool isName(const QByteArray &name);
    /// Reads all of it once, but gives up looking for more after `patience` milliseconds. Call it
    /// on a background thread. Nothing with a code if it cannot be read.
    static std::shared_ptr<const Package> read(const QByteArray &path, const Archives::GoOn &goOn,
                                               qint64 patience, NcErrorCode &code);
    /// "Debian package" and so on.
    QString kind() const;
};
