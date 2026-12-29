#pragma once

#include <QByteArray>
#include <QLatin1StringView>
#include <QList>

class QMimeData;

/// The form in which this program passes files to itself: paths, with a zero byte between them.
inline constexpr QLatin1StringView ownPathsFormat("application/x-native-commander-paths");

/// The local files that something dragged or copied consists of.
QList<QByteArray> pathsIn(const QMimeData *data);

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
