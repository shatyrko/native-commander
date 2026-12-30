#pragma once

#include <QByteArray>
#include <QByteArrayList>
#include <QImage>
#include <QLatin1StringView>
#include <QList>

class FilesOutside;
class QMimeData;

/// The form in which this program passes files to itself: paths, with a zero byte between them.
inline constexpr QLatin1StringView ownPathsFormat("application/x-native-commander-paths");
/// The one of GNOME, which also says whether they are to be moved.
inline constexpr QLatin1StringView gnomeFormat("x-special/gnome-copied-files");
/// The addresses of files, as other programs want them.
QByteArrayList addressesOf(const QList<QByteArray> &paths);

/// The local files that something dragged or copied consists of.
QList<QByteArray> pathsIn(const QMimeData *data);

/// Files in the clipboard, in the forms that the file managers of GNOME and KDE understand, too.
struct FilesOnClipboard {
    QList<QByteArray> paths;
    /// They are to be moved, not copied.
    bool cut = false;
};

void putFilesOnClipboard(const QList<QByteArray> &paths, bool cut);
/// The same for files of which some are in an archive. Owns `outside`.
void putFilesOnClipboard(const QList<QByteArray> &paths, FilesOutside *outside);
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
