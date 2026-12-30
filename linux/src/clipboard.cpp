#include "clipboard.h"

#include "files_outside.h"
#include "format.h"

#include <QBuffer>
#include <QClipboard>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QMimeData>
#include <QUrl>

using namespace Qt::StringLiterals;

namespace {

constexpr auto kdeFormat = "application/x-kde-cutselection"_L1;

/// A name that is no text survives as percent signs, which every program understands.
QByteArray addressOf(const QByteArray &path) {
    return "file://" + path.toPercentEncoding("/");
}

QByteArray pathOf(const QByteArray &address) {
    if (!address.startsWith("file:///"))
        return {};
    return QByteArray::fromPercentEncoding(address.sliced(7));
}

/// For a terminal or an editor.
QString textOf(const QList<QByteArray> &paths) {
    QStringList texts;
    for (const QByteArray &path : paths)
        texts << readable(path);
    return texts.join(u'\n');
}

/// The ending that tells other programs what the text is.
QLatin1StringView endingOf(const QByteArray &text) {
    const QByteArray start = text.first(qMin(text.size(), 400)).trimmed().toLower();
    if (start.startsWith("<!doctype html") || start.startsWith("<html"))
        return ".html"_L1;
    if (start.startsWith("<svg") || (start.startsWith("<?xml") && start.contains("<svg")))
        return ".svg"_L1;
    if (start.startsWith("<?xml"))
        return ".xml"_L1;
    if (start.startsWith("#!"))
        return start.contains("python") ? ".py"_L1 : ".sh"_L1;
    if ((start.startsWith('{') || start.startsWith('[')) && !QJsonDocument::fromJson(text).isNull())
        return ".json"_L1;
    return ".txt"_L1;
}

/// The forms in which a picture is a file already, the best first.
constexpr std::pair<QLatin1StringView, QLatin1StringView> pictureForms[] = {
    {"image/svg+xml"_L1, ".svg"_L1}, {"image/png"_L1, ".png"_L1},   {"image/jpeg"_L1, ".jpg"_L1},
    {"image/webp"_L1, ".webp"_L1},   {"image/avif"_L1, ".avif"_L1}, {"image/gif"_L1, ".gif"_L1},
};

} // namespace

QList<QByteArray> pathsIn(const QMimeData *data) {
    QList<QByteArray> paths;
    if (data->hasFormat(ownPathsFormat)) {
        for (const QByteArray &path : data->data(ownPathsFormat).split('\0'))
            if (path.startsWith('/'))
                paths.append(path);
        return paths;
    }
    const bool gnome = data->hasFormat(gnomeFormat);
    QByteArrayList addresses = data->data(gnome ? gnomeFormat : "text/uri-list"_L1).split('\n');
    if (gnome)
        addresses.removeFirst();
    for (const QByteArray &address : std::as_const(addresses)) {
        QByteArray path = pathOf(address.trimmed());
        while (path.size() > 1 && path.endsWith('/'))
            path.chop(1);
        if (path.size() > 1)
            paths.append(path);
    }
    return paths;
}

QByteArrayList addressesOf(const QList<QByteArray> &paths) {
    QByteArrayList addresses;
    for (const QByteArray &path : paths)
        addresses << addressOf(path);
    return addresses;
}

void putFilesOnClipboard(const QList<QByteArray> &paths, bool cut) {
    if (paths.isEmpty())
        return;
    const QByteArrayList addresses = addressesOf(paths);
    auto *data = new QMimeData;
    data->setData("text/uri-list"_L1, addresses.join("\r\n") + "\r\n");
    data->setData(gnomeFormat, (cut ? "cut\n" : "copy\n") + addresses.join('\n'));
    data->setData(kdeFormat, cut ? "1" : "0");
    data->setData(ownPathsFormat, paths.join('\0'));
    data->setText(textOf(paths));
    QGuiApplication::clipboard()->setMimeData(data);
}

void putFilesOnClipboard(const QList<QByteArray> &paths, FilesOutside *outside) {
    QMimeData *data = dataOutside(outside, paths);
    data->setData(kdeFormat, "0");
    data->setText(textOf(paths));
    QGuiApplication::clipboard()->setMimeData(data);
}

bool hasFilesOnClipboard() {
    const QMimeData *data = QGuiApplication::clipboard()->mimeData();
    return data &&
           (data->hasFormat(ownPathsFormat) || data->hasFormat(gnomeFormat) || data->hasUrls());
}

bool hasContentsOnClipboard() {
    const QMimeData *data = QGuiApplication::clipboard()->mimeData();
    return data && (data->hasText() || data->hasImage() ||
                    std::any_of(std::begin(pictureForms), std::end(pictureForms),
                                [&](const auto &form) { return data->hasFormat(form.first); }));
}

ContentsOnClipboard contentsOnClipboard() {
    ContentsOnClipboard contents;
    const QMimeData *data = QGuiApplication::clipboard()->mimeData();
    if (!data)
        return contents;
    if (data->data("x-kde-passwordManagerHint"_L1) == "secret") {
        contents.isSecret = true;
        return contents;
    }
    // Programs for texts and tables add a picture of what was copied, but it is the text that
    // counts.
    if (data->hasText()) {
        contents.bytes = data->text().toUtf8();
        if (!contents.bytes.trimmed().isEmpty()) {
            contents.name = QCoreApplication::translate("Clipboard", "Pasted text").toUtf8() +
                            endingOf(contents.bytes).data();
            return contents;
        }
        contents.bytes.clear();
    }
    const QByteArray name = QCoreApplication::translate("Clipboard", "Pasted picture").toUtf8();
    for (const auto &[form, ending] : pictureForms) {
        if (!data->hasFormat(form))
            continue;
        contents.bytes = data->data(form);
        if (!contents.bytes.isEmpty()) {
            contents.name = name + ending.data();
            return contents;
        }
    }
    contents.picture = qvariant_cast<QImage>(data->imageData());
    contents.name = name + ".png";
    return contents;
}

QByteArray pictureFile(const QImage &picture) {
    QByteArray bytes;
    QBuffer file(&bytes);
    file.open(QIODevice::WriteOnly);
    return picture.save(&file, "PNG") ? bytes : QByteArray();
}

FilesOnClipboard filesOnClipboard() {
    FilesOnClipboard files;
    const QMimeData *data = QGuiApplication::clipboard()->mimeData();
    if (!data)
        return files;
    // Files from archives are never cut, and asking for their addresses would unpack them.
    if (isFromArchive(data))
        files.cut = false;
    else if (data->hasFormat(gnomeFormat))
        files.cut = data->data(gnomeFormat).split('\n').constFirst().trimmed() == "cut";
    else if (data->hasFormat(kdeFormat))
        files.cut = data->data(kdeFormat).startsWith('1');
    files.paths = pathsIn(data);
    return files;
}
