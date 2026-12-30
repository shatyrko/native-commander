#include "picture_files.h"

#include "format.h"

#include <QBuffer>
#include <QColorSpace>
#include <QCoreApplication>
#include <QImageReader>
#include <QImageWriter>
#include <QPainter>
#include <QSet>

#include <array>

using namespace Qt::StringLiterals;

namespace {

struct About {
    QLatin1StringView title;
    QLatin1StringView ending;
    const char *name; ///< The one that Qt has for it.
    bool hasQuality;
    bool hasClearParts; ///< Otherwise they become white.
};

constexpr std::array all{
    About{"WebP"_L1, ".webp"_L1, "webp", true, true},
    About{"AVIF"_L1, ".avif"_L1, "avif", true, true},
    About{"PNG"_L1, ".png"_L1, "png", false, true},
    About{"JPEG"_L1, ".jpg"_L1, "jpeg", true, false},
    About{"TIFF"_L1, ".tiff"_L1, "tiff", false, true},
    About{"BMP"_L1, ".bmp"_L1, "bmp", false, false},
    About{"ICO"_L1, ".ico"_L1, "ico", false, true},
};

/// An icon cannot be larger.
constexpr int largestIcon = 256;
/// A picture in an archive has to be unpacked first.
constexpr quint64 mostUnpacked = quint64(1024) * 1024 * 1024;

const About &aboutOf(PictureFiles::Format format) {
    return all.at(static_cast<size_t>(format));
}

} // namespace

QList<PictureFiles::Format> PictureFiles::formats() {
    static const QList<Format> found = [] {
        const QList<QByteArray> can = QImageWriter::supportedImageFormats();
        QList<Format> formats;
        for (size_t i = 0; i < all.size(); ++i)
            if (can.contains(all.at(i).name))
                formats.append(static_cast<Format>(i));
        return formats;
    }();
    return found;
}

QString PictureFiles::titleOf(Format format) {
    return aboutOf(format).title;
}

QString PictureFiles::endingOf(Format format) {
    return aboutOf(format).ending;
}

bool PictureFiles::hasQuality(Format format) {
    return aboutOf(format).hasQuality;
}

bool PictureFiles::isPicture(const QByteArray &path) {
    static const QSet<QByteArray> endings = [] {
        const QList<QByteArray> can = QImageReader::supportedImageFormats();
        QSet<QByteArray> set(can.cbegin(), can.cend());
        set.remove("pdf");
        return set;
    }();
    const QByteArray name = nameOf(path);
    const qsizetype dot = name.lastIndexOf('.');
    return dot > 0 && endings.contains(name.sliced(dot + 1).toLower());
}

QImage PictureFiles::read(const QByteArray &path, const Archives::GoOn &goOn, QString &problem) {
    QByteArray file = path;
    if (Archives::isInside(path)) {
        const Archives::Taken taken = Archives::takeOut(path, mostUnpacked, goOn);
        if (taken.code != NC_OK) {
            // Nothing to say if somebody has stopped it.
            problem = taken.code == NC_ERROR_STOPPED ? QString() : taken.problem;
            return {};
        }
        file = taken.file;
    }
    QImageReader reader(readable(file));
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    QImageReader::setAllocationLimit(1024);
    QImage picture = reader.read();
    if (picture.isNull())
        problem = reader.errorString();
    return picture;
}

QByteArray PictureFiles::write(QImage picture, const Order &order, QString &problem) {
    const About &about = aboutOf(order.format);
    int longest = order.longest;
    if (order.format == Format::Ico)
        longest = longest > 0 ? qMin(longest, largestIcon) : largestIcon;
    // A small picture never becomes larger.
    if (longest > 0 && qMax(picture.width(), picture.height()) > longest)
        picture = picture.scaled(longest, longest, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (!about.hasClearParts && picture.hasAlphaChannel()) {
        QImage solid(picture.size(), QImage::Format_RGB32);
        solid.setColorSpace(picture.colorSpace());
        solid.fill(Qt::white);
        QPainter painter(&solid);
        painter.drawImage(0, 0, picture);
        painter.end();
        picture = solid;
    }
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    QImageWriter writer(&buffer, about.name);
    if (about.hasQuality)
        writer.setQuality(order.quality);
    if (order.format == Format::Jpeg)
        writer.setOptimizedWrite(true);
    if (order.format == Format::Tiff)
        writer.setCompression(1); // Without a loss.
    if (!writer.write(picture)) {
        problem = writer.errorString();
        return {};
    }
    return bytes;
}
