#include "clipboard.h"

#include "format.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QMimeData>
#include <QUrl>

using namespace Qt::StringLiterals;

namespace {

constexpr auto gnomeFormat = "x-special/gnome-copied-files"_L1;
constexpr auto kdeFormat = "application/x-kde-cutselection"_L1;
/// Paths are bytes and need not be text, so our own format keeps them as they are.
constexpr auto ownFormat = "application/x-native-commander-paths"_L1;

/// A name that is no text survives as percent signs, which every program understands.
QByteArray addressOf(const QByteArray &path) {
    return "file://" + path.toPercentEncoding("/");
}

QByteArray pathOf(const QByteArray &address) {
    if (!address.startsWith("file:///"))
        return {};
    return QByteArray::fromPercentEncoding(address.sliced(7));
}

} // namespace

QList<QByteArray> pathsIn(const QMimeData *data) {
    QList<QByteArray> paths;
    if (data->hasFormat(ownFormat)) {
        for (const QByteArray &path : data->data(ownFormat).split('\0'))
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

void putFilesOnClipboard(const QList<QByteArray> &paths, bool cut, bool packed) {
    if (paths.isEmpty())
        return;
    QByteArrayList addresses;
    QStringList texts;
    for (const QByteArray &path : paths) {
        addresses << addressOf(path);
        texts << readable(path);
    }
    auto *data = new QMimeData;
    if (!packed) {
        data->setData("text/uri-list"_L1, addresses.join("\r\n") + "\r\n");
        data->setData(gnomeFormat, (cut ? "cut\n" : "copy\n") + addresses.join('\n'));
    }
    data->setData(kdeFormat, cut ? "1" : "0");
    data->setData(ownFormat, paths.join('\0'));
    // For a terminal or an editor.
    data->setText(texts.join(u'\n'));
    QGuiApplication::clipboard()->setMimeData(data);
}

bool hasFilesOnClipboard() {
    const QMimeData *data = QGuiApplication::clipboard()->mimeData();
    return data && (data->hasFormat(ownFormat) || data->hasFormat(gnomeFormat) || data->hasUrls());
}

FilesOnClipboard filesOnClipboard() {
    FilesOnClipboard files;
    const QMimeData *data = QGuiApplication::clipboard()->mimeData();
    if (!data)
        return files;
    if (data->hasFormat(gnomeFormat))
        files.cut = data->data(gnomeFormat).split('\n').constFirst().trimmed() == "cut";
    else if (data->hasFormat(kdeFormat))
        files.cut = data->data(kdeFormat).startsWith('1');
    files.paths = pathsIn(data);
    return files;
}
