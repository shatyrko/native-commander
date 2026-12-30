#pragma once

#include "archives.h"

#include <QImage>
#include <QList>
#include <QString>

/// Pictures that become files of another format.
namespace PictureFiles {

/// In this order they stand in the settings, so new ones come at the end.
enum class Format { Webp, Avif, Png, Jpeg, Tiff, Bmp, Ico };

/// Those that this computer can write.
QList<Format> formats();
QString titleOf(Format format);
/// With its dot.
QString endingOf(Format format);
/// Whether a lower quality makes the file smaller.
bool hasQuality(Format format);

struct Order {
    Format format = Format::Webp;
    int quality = 80;
    int longest = 0; ///< The longer side, in points. 0 keeps the size.

    bool operator==(const Order &) const = default;
};

/// By its name.
bool isPicture(const QByteArray &path);

/// Upright, in its full size. Empty with a `problem`. Slow.
QImage read(const QByteArray &path, const Archives::GoOn &goOn, QString &problem);
/// The contents of the new file; empty with a `problem`. Slow.
QByteArray write(QImage picture, const Order &order, QString &problem);

} // namespace PictureFiles
