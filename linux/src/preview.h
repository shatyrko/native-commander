#pragma once

#include "archives.h"
#include "model.h"
#include "package.h"
#include "sheet_view.h"

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QSize>
#include <QString>

#include <optional>

class Listing;

/// The file in a folder that says what the folder is about.
struct Readme {
    QByteArray name; ///< Empty if there is none.
    QString text;
    bool isMarkdown = false;
    bool isCut = false;
    qint64 stamp = 0; ///< When it was changed, in nanoseconds.

    explicit operator bool() const { return !text.isEmpty(); }
};

/// What Quick View shows of one file, made on a background thread.
struct Preview {
    enum class Kind {
        Picture,
        Text,
        Markdown,
        Document, ///< Of another program, read as Markdown.
        Pdf,
        Folder,
        Package, ///< An archive, or something to install.
        Model,
        Font,
        Media, ///< A film or music.
        Bytes,
        Problem,
    };

    Kind kind = Kind::Problem;
    QByteArray path;
    /// Where its contents can be read. Of a file in an archive this is a copy.
    QByteArray file;
    QByteArray archive;    ///< Of a file in an archive.
    bool isLocked = false; ///< It needs a password that nobody has given yet.
    bool isGivenUp = false;
    qint64 size = 0;
    qint64 modified = 0;
    /// The same in nanoseconds: whether the file, or its archive, is still the one that was read.
    qint64 stamp = 0;

    QImage picture;
    QSize pictureSize; ///< Of the file; the picture itself may be smaller.
    QString text;      ///< Of a text, or what is wrong.
    QString language;  ///< Of a program text, see Highlighter.
    /// As it is written, of a document that people also read that way, such as a web page, and of a
    /// text that got better line breaks.
    QString source;
    QList<Sheet> sheets;             ///< Of a document that is nothing but tables.
    QHash<QString, QImage> pictures; ///< Of a document, by the names in its text.
    std::shared_ptr<const Package> package;
    std::shared_ptr<const Model> model;
    QByteArray font;        ///< The whole file.
    qint64 packedSize = 0;  ///< Of a file that was compressed alone, before it was unpacked.
    bool isFromEnd = false; ///< The end of a log is what somebody wants to see.
    bool isCut = false;     ///< Only the beginning was read, or the end.
    qsizetype lines = 0;
    size_t folders = 0;
    size_t files = 0;
    Readme readme; ///< Of a folder.

    /// Nobody keeps this in memory for later.
    bool isHeavy() const {
        return font.size() > 16 * 1024 * 1024 || (model && model->triangles() > 1'000'000);
    }
    bool isPictureReduced() const { return picture.width() < pictureSize.width(); }
};

/// Reads a file. Never waits for one that is not a file, such as a pipe. A big picture is made
/// smaller while it is read, which is much faster; `wholePicture` keeps every pixel. A file in an
/// archive has to be unpacked first, which `goOn` can end.
Preview loadPreview(const QByteArray &path, bool wholePicture = false,
                    const Archives::GoOn &goOn = {});
/// The text of a file, or nothing if it is something else, longer than `most` or, with a `problem`,
/// if it cannot be read. Slow, like every look into a file.
std::optional<QString> readText(const QByteArray &path, qint64 most, QString &problem);
/// The name of the README in a folder; empty if there is none.
QByteArray readmeIn(const Listing &listing);
/// Reads its beginning. Slow, like every look into a file.
Readme readReadme(const QByteArray &path, const QByteArray &name);
/// Whether the file has changed since it was read. Asks the disk.
bool isOutdated(const Preview &preview);
