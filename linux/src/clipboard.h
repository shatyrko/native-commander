#pragma once

#include <QByteArray>
#include <QList>

/// Files in the clipboard, in the forms that the file managers of GNOME and KDE understand, too.
struct FilesOnClipboard {
    QList<QByteArray> paths;
    /// They are to be moved, not copied.
    bool cut = false;
};

/// `packed`: they are in an archive, where only this program finds them.
void putFilesOnClipboard(const QList<QByteArray> &paths, bool cut, bool packed = false);
FilesOnClipboard filesOnClipboard();
/// Quick: does not read the paths.
bool hasFilesOnClipboard();
