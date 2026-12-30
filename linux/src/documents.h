#pragma once

#include "archives.h"

#include <QHash>
#include <QStringList>

/// Documents of other programs, read as Markdown by the core: Word, Excel, PowerPoint,
/// OpenDocument, books, web pages, tables, PDF files, and with the help of Tesseract also scans and
/// pictures.
namespace Documents {

enum class Reading {
    Unknown,
    Document, ///< Read in a moment.
    Printed,  ///< A PDF. If its pages are pictures, the letters have to be recognized.
    Picture,  ///< Letters in it can be recognized.
};
/// How a file with this name would be read. Does not ask the disk.
Reading readingOf(const QByteArray &path);

/// The languages in which letters can be recognized; none if Tesseract is not installed. Asks
/// another program, so call it on a background thread.
QStringList languages();

struct Wish {
    bool whole = false; ///< Everything, and not only what somebody looks at.
    /// Recognize letters in these languages, such as "eng+ukr".
    std::optional<QString> languages;
    Archives::GoOn goOn;
    /// Is told how many pages of a scan are done, on the thread that reads.
    std::function<void(size_t done, size_t of)> progress;
};

struct Result {
    NcErrorCode code = NC_OK;
    /// What is wrong, for people; for `NC_ERROR_MISSING` the name of the program.
    QString problem;
    QString markdown;
    QHash<QString, QByteArray> pictures; ///< By the names that stand in the text.
    QByteArray saved;                    ///< The file that was written.
    QByteArray savedPictures;            ///< The folder with its pictures, if there are any.
};
/// Takes long; call it on a background thread.
Result read(const QByteArray &file, const Wish &wish);
/// The same, and writes it into a folder as "name.md", without replacing anything.
Result convert(const QByteArray &file, const Wish &wish, const QByteArray &folder,
               const QString &name);
/// A text that is no document. It is only read, or written into a folder if there is one.
Result readPlain(const QByteArray &file, qint64 most, const QByteArray &folder,
                 const QString &name);
/// A text such as JSON that a program has written without line breaks, with a line for every part
/// of it. Empty if there is nothing to improve.
QString tidied(const QByteArray &name, const QString &text);
/// What to tell a person about a file that could not be read.
QString problemText(const Result &result);

/// The folders with notes of Obsidian; the one used last comes first. Asks the disk.
QList<QByteArray> vaults();

} // namespace Documents
