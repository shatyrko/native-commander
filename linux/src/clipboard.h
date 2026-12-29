#pragma once

#include <QByteArray>
#include <QImage>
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

/// A text or a picture on the clipboard, and the name of the file that it would become.
struct ContentsOnClipboard {
    QByteArray name;
    QByteArray bytes;
    /// Another program gave no file but only the points of a picture. `pictureFile` makes a file of
    /// them.
    QImage picture;
    /// A password, by the word of the program that has put it there. It must not end up in a file.
    bool isSecret = false;

    bool isEmpty() const { return bytes.isEmpty() && picture.isNull(); }
};

ContentsOnClipboard contentsOnClipboard();
/// Quick: does not read the contents.
bool hasContentsOnClipboard();
/// Takes a moment for a large picture.
QByteArray pictureFile(const QImage &picture);
