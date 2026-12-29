#pragma once

#include <QByteArray>
#include <QImage>
#include <QSize>
#include <QString>

/// What Quick View shows of one file, made on a background thread.
struct Preview {
    enum class Kind {
        Picture,
        Text,
        Markdown,
        Pdf,
        Folder,
        Bytes,
        Problem,
    };

    Kind kind = Kind::Problem;
    QByteArray path;
    qint64 size = 0;
    qint64 modified = 0;
    qint64 stamp = 0; ///< The same in nanoseconds: whether the file is still the one that was read.

    QImage picture;
    QSize pictureSize;  ///< Of the file; the picture itself may be smaller.
    QString text;       ///< Of a text, or what is wrong.
    QString language;   ///< Of a program text, see Highlighter.
    bool isCut = false; ///< Only the beginning was read.
    qsizetype lines = 0;
    size_t folders = 0;
    size_t files = 0;

    bool isPictureReduced() const { return picture.width() < pictureSize.width(); }
};

/// Reads a file. Never waits for one that is not a file, such as a pipe. A big picture is made
/// smaller while it is read, which is much faster; `wholePicture` keeps every pixel.
Preview loadPreview(const QByteArray &path, bool wholePicture = false);
/// Whether the file has changed since it was read. Asks the disk.
bool isOutdated(const Preview &preview);
