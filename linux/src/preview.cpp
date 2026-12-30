#include "preview.h"

#include "documents.h"
#include "format.h"
#include "highlighter.h"
#include "icons.h"
#include "listing.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QFile>
#include <QImageReader>
#include <QRegularExpression>
#include <QSet>
#include <QStringDecoder>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace {

constexpr qint64 mostText = 2 * 1024 * 1024;
constexpr qint64 mostBytes = 16 * 1024;
constexpr qsizetype longestLine = 4000;
/// Nobody wants to wait for a look at a larger file in an archive.
constexpr quint64 mostUnpacked = quint64(512) * 1024 * 1024;
/// A longer README is a book, and a folder shows only its beginning.
constexpr qint64 mostReadme = 128 * 1024;
/// Of a document. The others are left out.
constexpr int mostPictures = 60;
constexpr int widestPicture = 1600;
/// Bigger pictures are first read at about this size.
constexpr int reducedSide = 3000;
/// In megabytes, for one picture.
constexpr int mostPictureMemory = 1024;
/// So long somebody waits for what lies in an archive, in milliseconds. Then a part is enough.
constexpr qint64 mostPatience = 3000;
/// A file that was compressed alone is shown as if it was not, up to this size.
constexpr quint64 mostUnpackedAlone = quint64(128) * 1024 * 1024;
constexpr qint64 mostFont = 64 * 1024 * 1024;

qint64 stampOf(const struct stat &info) {
    return static_cast<qint64>(info.st_mtim.tv_sec) * 1'000'000'000 + info.st_mtim.tv_nsec;
}

QString translated(const char *text) {
    return QCoreApplication::translate("QuickView", text);
}

QString extensionOf(const QByteArray &path) {
    const QString name = readable(nameOf(path));
    const qsizetype dot = name.lastIndexOf(u'.');
    return dot < 0 ? QString() : name.sliced(dot + 1).toLower();
}

bool isPictureName(const QString &extension) {
    static const QSet<QByteArray> formats = [] {
        const QList<QByteArray> all = QImageReader::supportedImageFormats();
        QSet<QByteArray> set(all.cbegin(), all.cend());
        set.remove("pdf");
        return set;
    }();
    return formats.contains(extension.toLatin1());
}

bool looksLikeText(QByteArrayView head) {
    if (head.startsWith("\xFF\xFE") || head.startsWith("\xFE\xFF"))
        return true;
    int strange = 0;
    for (const char byte : head) {
        if (byte == '\0')
            return false;
        const auto code = static_cast<unsigned char>(byte);
        strange +=
            code < 32 && byte != '\n' && byte != '\r' && byte != '\t' && byte != '\f' && byte != 27;
    }
    return strange * 50 <= head.size();
}

/// UTF-8 or UTF-16; if it is neither, the old Cyrillic encoding of Windows when most letters would
/// be Cyrillic, and Latin-1 otherwise.
QString decoded(QByteArray bytes, bool isCut) {
    if (const auto encoding = QStringConverter::encodingForData(bytes)) {
        QStringDecoder decoder(*encoding);
        return decoder(bytes);
    }
    if (isCut) {
        // Do not judge a letter that was cut in half.
        while (!bytes.isEmpty() && (static_cast<unsigned char>(bytes.back()) & 0xC0) == 0x80)
            bytes.chop(1);
        if (!bytes.isEmpty() && static_cast<unsigned char>(bytes.back()) >= 0xC0)
            bytes.chop(1);
    }
    QStringDecoder utf8(QStringConverter::Utf8);
    const QString text = utf8(bytes);
    if (!utf8.hasError())
        return text;
    qsizetype high = 0;
    qsizetype cyrillic = 0;
    for (const char byte : std::as_const(bytes)) {
        const auto code = static_cast<unsigned char>(byte);
        high += code >= 0x80;
        cyrillic += code >= 0xC0;
    }
    if (cyrillic * 10 >= high * 8) {
        QStringDecoder windows("windows-1251");
        if (windows.isValid())
            return windows(bytes);
    }
    return QString::fromLatin1(bytes);
}

/// A line of a megabyte would take seconds to lay out.
QString withoutEndlessLines(const QString &text) {
    qsizetype start = 0;
    bool any = false;
    QString result;
    while (start < text.size()) {
        qsizetype end = text.indexOf(u'\n', start);
        if (end < 0)
            end = text.size();
        if (end - start > longestLine) {
            if (!any)
                result = text.first(start);
            any = true;
            for (qsizetype at = start; at < end; at += longestLine)
                result.append(QStringView(text).sliced(at, qMin(longestLine, end - at)))
                    .append(u'\n');
        } else if (any) {
            result.append(QStringView(text).sliced(start, end - start)).append(u'\n');
        }
        start = end + 1;
    }
    return any ? result : text;
}

QString asBytes(const QByteArray &data) {
    QString text;
    for (qsizetype at = 0; at < data.size(); at += 16) {
        const QByteArray line = data.sliced(at, qMin<qsizetype>(16, data.size() - at));
        text += QString::number(at, 16).rightJustified(8, u'0') + "  "_L1;
        text += QString::fromLatin1(line.toHex(' ')).leftJustified(50);
        for (const char byte : line)
            text += byte >= 32 && byte < 127 ? QLatin1Char(byte) : QLatin1Char('.');
        text += u'\n';
    }
    return text;
}

bool readPicture(QFile &file, Preview &preview, bool whole) {
    file.seek(0);
    QImageReader reader(&file);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    QImageReader::setAllocationLimit(mostPictureMemory);
    QSize size = reader.size();
    if (size.isValid() && !whole) {
        const int side = qMax(size.width(), size.height());
        const bool drawn = reader.format().startsWith("svg");
        // A drawing is sharp at every size, so a small one is made bigger.
        if (side > reducedSide * 3 / 2 || (drawn && side < reducedSide / 2))
            reader.setScaledSize(size.scaled(QSize(reducedSide, reducedSide), Qt::KeepAspectRatio));
        if (drawn)
            size = size.scaled(QSize(reducedSide, reducedSide), Qt::KeepAspectRatio);
    }
    preview.picture = reader.read();
    if (preview.picture.isNull()) {
        const qint64 needed = qint64(4) * size.width() * size.height();
        if (!size.isValid() || needed < qint64(mostPictureMemory) * 1024 * 1024)
            return false;
        preview.kind = Preview::Kind::Problem;
        preview.text = translated("This picture is too large to show it here: %1 × %2 points")
                           .arg(formatCount(size.width()), formatCount(size.height()));
        return true;
    }
    if (reader.transformation() & QImageIOHandler::TransformationRotate90)
        size.transpose();
    preview.pictureSize = size.isValid() ? size : preview.picture.size();
    preview.kind = Preview::Kind::Picture;
    return true;
}

/// Texts that somebody may want to see as they are written.
bool isWrittenByHand(const QString &extension) {
    static const QSet<QString> written{u"html"_s, u"htm"_s, u"xhtml"_s,
                                       u"csv"_s,  u"tsv"_s, u"ipynb"_s};
    return written.contains(extension);
}

/// Tables that people look at like in a spreadsheet.
bool isSheet(const QString &extension) {
    static const QSet<QString> sheets{u"csv"_s,  u"tsv"_s, u"xlsx"_s, u"xlsm"_s, u"xltx"_s,
                                      u"xltm"_s, u"ods"_s, u"ots"_s,  u"fods"_s};
    return sheets.contains(extension);
}

bool isDatabase(const QByteArray &head) {
    return head.startsWith("SQLite format 3\0"_ba);
}

/// The newest lines of a log are at its end.
bool isLog(const QByteArray &path) {
    static const QRegularExpression name(u"\\.log([.-][0-9]+)?$"_s,
                                         QRegularExpression::CaseInsensitiveOption);
    return name.match(readable(nameOf(path))).hasMatch();
}

bool isFont(const QByteArray &head, const QString &extension) {
    static const QSet<QString> endings{u"ttf"_s, u"otf"_s,  u"ttc"_s,
                                       u"otc"_s, u"woff"_s, u"woff2"_s};
    if (!endings.contains(extension))
        return false;
    for (const QByteArrayView start : {"\0\1\0\0"_ba, "OTTO"_ba, "true"_ba, "ttcf"_ba, "wOF"_ba})
        if (head.startsWith(start))
            return true;
    return false;
}

/// Something that is played.
bool isMedia(const QByteArray &path) {
    const Icon icon = iconForName(readable(nameOf(path)));
    return icon == Icon::Film || icon == Icon::Music;
}

/// Reads a document as a page. Without one the file is shown like any other.
bool readDocument(Preview &preview, const Archives::GoOn &goOn, bool isTables) {
    Documents::Wish wish;
    wish.goOn = goOn;
    const Documents::Result result = Documents::read(preview.file, wish);
    preview.isGivenUp = result.code == NC_ERROR_STOPPED;
    if (result.code == NC_ERROR_LOCKED) {
        preview.kind = Preview::Kind::Problem;
        preview.text = translated("This document is protected by a password. Open it in another "
                                  "application to read it.");
        return true;
    }
    if (result.code != NC_OK || result.markdown.isEmpty())
        return preview.isGivenUp;
    preview.kind = Preview::Kind::Document;
    preview.text = result.markdown;
    if (isTables)
        preview.sheets = sheetsIn(preview.text);
    int shown = 0;
    for (auto it = result.pictures.cbegin(); it != result.pictures.cend(); ++it) {
        if (++shown > mostPictures)
            break;
        QBuffer buffer;
        buffer.setData(it.value());
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer);
        reader.setDecideFormatFromContent(true);
        if (const QSize size = reader.size(); size.width() > widestPicture)
            reader.setScaledSize(size.scaled(widestPicture, size.height(), Qt::KeepAspectRatio));
        if (const QImage picture = reader.read(); !picture.isNull())
            preview.pictures.insert(it.key(), picture);
    }
    return true;
}

/// What an archive says about itself, or what is in a file that was compressed alone. Without
/// either the file is shown like any other.
bool readPackage(Preview &preview, bool wholePicture, const Archives::GoOn &goOn) {
    NcErrorCode code = NC_OK;
    preview.package = Package::read(preview.file, goOn, mostPatience, code);
    preview.isGivenUp = goOn && !goOn->load();
    if (preview.isGivenUp)
        return true;
    if (code == NC_ERROR_LOCKED) {
        preview.isLocked = true;
        preview.kind = Preview::Kind::Problem;
        preview.text = translated("This archive is protected by a password");
        return true;
    }
    if (!preview.package)
        return false;
    preview.kind = Preview::Kind::Package;
    const Package &package = *preview.package;
    if (package.sort != NC_SORT_ONE_FILE || package.parts.size() != 1 || package.isCut ||
        package.size > mostUnpackedAlone)
        return true;
    Preview inside =
        loadPreview(joined(preview.file, package.parts.constFirst().name), wholePicture, goOn);
    if (inside.kind == Preview::Kind::Problem && !inside.isGivenUp)
        return true;
    inside.path = preview.path;
    inside.archive = preview.archive.isEmpty() ? preview.path : preview.archive;
    inside.stamp = preview.stamp;
    inside.modified = preview.modified;
    inside.packedSize = preview.size;
    preview = std::move(inside);
    return true;
}

} // namespace

Preview loadPreview(const QByteArray &path, bool wholePicture, const Archives::GoOn &goOn) {
    Preview preview;
    preview.path = preview.file = path;
    const auto problem = [&](const QString &text) {
        preview.kind = Preview::Kind::Problem;
        preview.text = text;
        return preview;
    };

    const auto folder = [&](const Listing &listing) {
        preview.kind = Preview::Kind::Folder;
        preview.folders = listing.totalFolders();
        preview.files = listing.total() - preview.folders;
        if (const QByteArray name = readmeIn(listing); !name.isEmpty()) {
            const QByteArray readme = joined(path, name);
            preview.readme = readReadme(listing.archive().isEmpty()
                                            ? readme
                                            : Archives::takeOut(readme, mostReadme, goOn).file,
                                        name);
        }
        return preview;
    };

    // O_NONBLOCK: opening a pipe would wait until somebody writes into it.
    const auto open = [&] {
        return ::open(preview.file.constData(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    };
    int descriptor = open();
    struct stat info{};
    if (descriptor < 0 && errno == ENOTDIR) {
        preview.archive = Archives::of(path);
        if (::stat(preview.archive.constData(), &info) == 0)
            preview.stamp = stampOf(info);
        const Archives::Taken taken = Archives::takeOut(path, mostUnpacked, goOn);
        switch (taken.code) {
        case NC_OK:
            break;
        case NC_ERROR_LOCKED:
            preview.isLocked = true;
            return problem(translated("This file is protected by a password"));
        case NC_ERROR_STOPPED:
            preview.isGivenUp = true;
            return preview;
        case NC_ERROR_TOO_LARGE:
            return problem(translated("This file is too large to show it from an archive. Copy it "
                                      "out first."));
        default:
            if (const Listing::Opened opened = Listing::open(path); opened.listing)
                return folder(*opened.listing);
            return problem(taken.problem);
        }
        preview.file = taken.file;
        descriptor = open();
    }
    if (descriptor < 0 || ::fstat(descriptor, &info) != 0) {
        const int error = errno;
        if (descriptor >= 0)
            ::close(descriptor);
        return problem(error == EACCES ? translated("You have no permission to read this file")
                                       : QString::fromLocal8Bit(std::strerror(error)));
    }
    preview.size = info.st_size;
    preview.modified = info.st_mtime;
    if (preview.archive.isEmpty())
        preview.stamp = stampOf(info);
    QFile file;
    if (!file.open(descriptor, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        ::close(descriptor);
        return problem(file.errorString());
    }
    if (S_ISDIR(info.st_mode)) {
        const Listing::Opened opened = Listing::open(path);
        return opened.listing ? folder(*opened.listing) : problem(opened.error);
    }
    if (!S_ISREG(info.st_mode))
        return problem(
            translated("This is not a file with contents, but a device or a connection"));

    const QByteArray head = file.peek(8192);
    const QString extension = extensionOf(path);
    if (head.startsWith("%PDF-")) {
        preview.kind = Preview::Kind::Pdf;
        return preview;
    }
    const bool isText = looksLikeText(head);
    if (Model::isName(path) && !head.isEmpty()) {
        NcErrorCode code = NC_OK;
        preview.model = Model::read(preview.file, goOn, code);
        preview.isGivenUp = code == NC_ERROR_STOPPED;
        if (preview.model || preview.isGivenUp) {
            preview.kind = Preview::Kind::Model;
            return preview;
        }
    }
    const bool hasTables = isDatabase(head);
    if ((hasTables || Documents::readingOf(path) == Documents::Reading::Document) &&
        !head.isEmpty() && readDocument(preview, goOn, hasTables || isSheet(extension))) {
        if (preview.kind == Preview::Kind::Document && isText && isWrittenByHand(extension)) {
            preview.isCut = info.st_size > mostText;
            file.seek(0);
            preview.source = decoded(file.read(mostText), preview.isCut);
            preview.source.replace("\r\n"_L1, "\n"_L1);
            preview.lines = preview.source.count(u'\n') + 1;
            preview.source = withoutEndlessLines(preview.source);
            preview.language = Highlighter::languageOf(readable(nameOf(path)), {});
        }
        return preview;
    }
    if (isFont(head, extension) && info.st_size <= mostFont) {
        preview.kind = Preview::Kind::Font;
        preview.font = file.readAll();
        return preview;
    }
    if (!isText && !head.isEmpty() && isMedia(path)) {
        preview.kind = Preview::Kind::Media;
        return preview;
    }
    if (!isText && !head.isEmpty() && Package::isName(nameOf(path)) &&
        readPackage(preview, wholePicture, goOn))
        return preview;
    if ((isPictureName(extension) || !isText) && !head.isEmpty() &&
        readPicture(file, preview, wholePicture))
        return preview;

    file.seek(0);
    if (!isText) {
        preview.kind = Preview::Kind::Bytes;
        preview.text = asBytes(file.read(mostBytes));
        preview.isCut = info.st_size > mostBytes;
        return preview;
    }
    preview.isCut = info.st_size > mostText;
    preview.isFromEnd = isLog(path);
    if (preview.isFromEnd && preview.isCut) {
        // The first line is probably not a whole one.
        file.seek(info.st_size - mostText);
        const QByteArray end = file.read(mostText);
        preview.text = decoded(end.sliced(end.indexOf('\n') + 1), false);
    } else {
        preview.text = decoded(file.read(mostText), preview.isCut);
    }
    preview.text.replace("\r\n"_L1, "\n"_L1);
    preview.lines = preview.text.count(u'\n') + 1;
    if (extension == "md"_L1 || extension == "markdown"_L1) {
        preview.kind = Preview::Kind::Markdown;
        preview.language = u"markdown"_s;
    } else {
        preview.kind = Preview::Kind::Text;
        preview.language = Highlighter::languageOf(
            readable(nameOf(path)), preview.text.first(qMin<qsizetype>(200, preview.text.size())));
        const QString tidy =
            preview.isCut ? QString() : Documents::tidied(nameOf(path), preview.text);
        preview.text = withoutEndlessLines(preview.text);
        if (!tidy.isEmpty()) {
            preview.source = std::exchange(preview.text, tidy);
            preview.lines = 0;
        }
    }
    return preview;
}

std::optional<QString> readText(const QByteArray &path, qint64 most, QString &problem) {
    struct stat info{};
    if (::stat(path.constData(), &info) == 0 && !S_ISREG(info.st_mode))
        return std::nullopt;
    QFile file(readable(path));
    if (!file.open(QIODevice::ReadOnly)) {
        problem = file.errorString();
        return std::nullopt;
    }
    if (file.size() > most || !looksLikeText(file.peek(8192)))
        return std::nullopt;
    return decoded(file.readAll(), false).replace("\r\n"_L1, "\n"_L1);
}

QByteArray readmeIn(const Listing &listing) {
    for (const char *name : {"README.md", "Readme.md", "readme.md", "README.markdown", "README",
                             "README.txt", "Readme.txt", "readme.txt", "README.rst"}) {
        const auto id = listing.find(name);
        if (const auto row = id ? listing.entry(*id) : std::nullopt; row && !isFolderLike(*row))
            return name;
    }
    return {};
}

Readme readReadme(const QByteArray &path, const QByteArray &name) {
    Readme readme;
    readme.name = name;
    struct stat info{};
    if (::stat(path.constData(), &info) != 0 || !S_ISREG(info.st_mode))
        return readme;
    readme.stamp = stampOf(info);
    QFile file(readable(path));
    if (!file.open(QIODevice::ReadOnly) || !looksLikeText(file.peek(8192)))
        return readme;
    readme.isCut = info.st_size > mostReadme;
    readme.text = decoded(file.read(mostReadme), readme.isCut);
    readme.text.replace("\r\n"_L1, "\n"_L1);
    readme.isMarkdown = name.endsWith(".md") || name.endsWith(".markdown");
    return readme;
}

bool isOutdated(const Preview &preview) {
    struct stat info{};
    const bool packed = !preview.archive.isEmpty();
    if (::stat((packed ? preview.archive : preview.path).constData(), &info) != 0)
        return preview.stamp != 0;
    if (stampOf(info) != preview.stamp || (!packed && info.st_size != preview.size))
        return true;
    // A folder does not change when something is written into one of its files.
    return !packed && preview.readme.stamp != 0 &&
           (::stat(joined(preview.path, preview.readme.name).constData(), &info) != 0 ||
            stampOf(info) != preview.readme.stamp);
}
