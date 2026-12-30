#include "documents.h"

#include "format.h"
#include "preview.h"

#include <native_commander_documents.h>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

using namespace Qt::StringLiterals;

namespace {

const uint8_t *bytes(const QByteArray &text) {
    return reinterpret_cast<const uint8_t *>(text.constData());
}

size_t length(const QByteArray &text) {
    return static_cast<size_t>(text.size());
}

QByteArray view(const uint8_t *data, size_t size) {
    return {reinterpret_cast<const char *>(data), static_cast<qsizetype>(size)};
}

/// A list in which every entry ends with a zero.
QList<QByteArray> listed(NcBytes from) {
    QList<QByteArray> all = view(from.data, from.length).split('\0');
    nc_bytes_free(from);
    all.removeAll(QByteArray());
    return all;
}

QString messageOf(const NcError &error) {
    return QString::fromUtf8(error.message);
}

struct Freer {
    void operator()(NcDocument *document) const { nc_document_free(document); }
};
using Pointer = std::unique_ptr<NcDocument, Freer>;

Pointer open(const QByteArray &file, const Documents::Wish &wish, Documents::Result &result) {
    const QByteArray languages = wish.languages.value_or(QString()).toUtf8();
    NcReadWish asked{};
    asked.whole = wish.whole;
    asked.recognize = wish.languages.has_value();
    asked.languages = bytes(languages);
    asked.languages_length = length(languages);
    asked.context = const_cast<Documents::Wish *>(&wish);
    asked.go_on = [](void *context, size_t done, size_t of) {
        const auto *mine = static_cast<const Documents::Wish *>(context);
        if (of > 0 && mine->progress)
            mine->progress(done, of);
        return !mine->goOn || mine->goOn->load();
    };
    NcError error{};
    Pointer document(nc_document_read(bytes(file), length(file), &asked, &error));
    if (!document) {
        result.code = static_cast<NcErrorCode>(error.code);
        result.problem = messageOf(error);
    }
    return document;
}

void save(const Pointer &document, const QByteArray &folder, const QString &name,
          Documents::Result &result) {
    const QByteArray wanted = name.toUtf8();
    NcError error{};
    const QList<QByteArray> saved = listed(nc_document_save(
        document.get(), bytes(folder), length(folder), bytes(wanted), length(wanted), &error));
    if (saved.isEmpty()) {
        result.code = static_cast<NcErrorCode>(error.code);
        result.problem = messageOf(error);
        return;
    }
    result.saved = saved.constFirst();
    result.savedPictures = saved.value(1);
}

QString translated(const char *text) {
    return QCoreApplication::translate("Documents", text);
}

} // namespace

namespace Documents {

Reading readingOf(const QByteArray &path) {
    switch (nc_document_reading(bytes(path), length(path))) {
    case NC_READING_DOCUMENT:
        return Reading::Document;
    case NC_READING_PRINTED:
        return Reading::Printed;
    case NC_READING_PICTURE:
        return Reading::Picture;
    default:
        return Reading::Unknown;
    }
}

QStringList languages() {
    QStringList all;
    for (const QByteArray &language : listed(nc_recognized_languages()))
        all << QString::fromUtf8(language);
    return all;
}

Result read(const QByteArray &file, const Wish &wish) {
    Result result;
    const Pointer document = open(file, wish, result);
    if (!document)
        return result;
    size_t size = 0;
    const uint8_t *text = nc_document_markdown(document.get(), &size);
    result.markdown = QString::fromUtf8(view(text, size));
    for (size_t index = 0; index < nc_document_picture_count(document.get()); ++index) {
        const uint8_t *name = nullptr;
        size_t nameSize = 0;
        const uint8_t *data = nc_document_picture(document.get(), index, &name, &nameSize, &size);
        result.pictures.insert(QString::fromUtf8(view(name, nameSize)), view(data, size));
    }
    return result;
}

Result convert(const QByteArray &file, const Wish &wish, const QByteArray &folder,
               const QString &name) {
    Result result;
    const Pointer document = open(file, wish, result);
    if (document)
        save(document, folder, name, result);
    return result;
}

QString tidied(const QByteArray &name, const QString &text) {
    const QByteArray plain = text.toUtf8();
    const NcBytes made = nc_text_tidy(bytes(name), length(name), bytes(plain), length(plain));
    const QString tidy = QString::fromUtf8(view(made.data, made.length));
    nc_bytes_free(made);
    return tidy;
}

Result readPlain(const QByteArray &path, qint64 most, const QByteArray &folder,
                 const QString &name) {
    Result result;
    const std::optional<QString> text = readText(path, most, result.problem);
    if (!text) {
        result.code = result.problem.isEmpty() ? NC_ERROR_NOT_TEXT : NC_ERROR_OTHER;
        return result;
    }
    result.markdown = *text;
    if (!folder.isEmpty()) {
        const QByteArray utf8 = text->toUtf8();
        save(Pointer(nc_document_from_text(bytes(utf8), length(utf8))), folder, name, result);
    }
    return result;
}

QString problemText(const Result &result) {
    switch (result.code) {
    case NC_ERROR_LOCKED:
        return translated("It is protected by a password.");
    case NC_ERROR_DAMAGED:
        return translated("It is damaged, or it is something else than its name says.");
    case NC_ERROR_TOO_LARGE:
        return translated("It is too large.");
    case NC_ERROR_NO_TEXT:
        return translated("There is no text in it.");
    case NC_ERROR_NOT_TEXT:
        return translated("This kind of file cannot be read as a text.");
    case NC_ERROR_MISSING:
        return result.problem == "tesseract"_L1
                   ? translated("Tesseract is needed to recognize letters. Install the package "
                                "“tesseract” and the data for your languages.")
                   : translated("Poppler is needed to read PDF files. Install the package "
                                "“poppler” or “poppler-utils”.");
    default:
        return result.problem;
    }
}

QList<QByteArray> vaults() {
    const QString places[] = {
        QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
            "/obsidian/obsidian.json"_L1,
        QDir::homePath() + "/.var/app/md.obsidian.Obsidian/config/obsidian/obsidian.json"_L1,
        QDir::homePath() + "/snap/obsidian/current/.config/obsidian/obsidian.json"_L1,
    };
    QList<QByteArray> vaults;
    for (const QString &place : places) {
        const QByteArray list = place.toUtf8();
        for (const QByteArray &vault : listed(nc_obsidian_vaults(bytes(list), length(list))))
            if (!vaults.contains(vault) && QFileInfo(readable(vault)).isDir())
                vaults.append(vault);
    }
    return vaults;
}

} // namespace Documents
