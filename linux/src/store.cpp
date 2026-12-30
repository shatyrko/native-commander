#include "store.h"

#include "format.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>

#include <cstdio>

using namespace Qt::StringLiterals;

namespace {

QString encoded(const QByteArray &path) {
    return QString::fromLatin1(path.toPercentEncoding("/ "));
}

QByteArray decoded(const QString &text) {
    return QByteArray::fromPercentEncoding(text.toLatin1());
}

QJsonObject readObject(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
    if (document.isObject())
        return document.object();
    // Keep what cannot be read: a person may have made a mistake in it while editing.
    QFile::remove(path + ".broken"_L1);
    file.rename(path + ".broken"_L1);
    std::fprintf(stderr, "native-commander: %s could not be read (%s) and was put aside\n",
                 qUtf8Printable(path), qUtf8Printable(error.errorString()));
    return {};
}

void writeObject(const QString &path, const QJsonObject &object) {
    // Either the old file or the whole new one, never a half.
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return;
    file.write(QJsonDocument(object).toJson());
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    if (!file.commit())
        std::fprintf(stderr, "native-commander: %s could not be written: %s\n",
                     qUtf8Printable(path), qUtf8Printable(file.errorString()));
}

QList<Favorite> usualFavorites() {
    QList<Favorite> favorites{{homeFolder(), QString()}};
    for (const auto place : {QStandardPaths::DesktopLocation, QStandardPaths::DocumentsLocation,
                             QStandardPaths::DownloadLocation, QStandardPaths::PicturesLocation}) {
        const QByteArray path = QFile::encodeName(QStandardPaths::writableLocation(place));
        // A system without such a folder names the home folder instead.
        if (path != homeFolder() && QFile::exists(readable(path)))
            favorites.append({path, QString()});
    }
    return favorites;
}

} // namespace

QString Store::folder() {
    const QString own = qEnvironmentVariable("NATIVE_COMMANDER_HOME");
    return own.isEmpty() ? QDir::homePath() + "/.native-commander"_L1 : own;
}

Store::Store(QObject *parent) : QObject(parent) {
    m_later.setSingleShot(true);
    m_later.setInterval(600);
    connect(&m_later, &QTimer::timeout, this, &Store::saveNow);
    load();
}

Store::~Store() {
    if (m_unsaved)
        saveNow();
}

void Store::load() {
    state = readObject(folder() + "/state.json"_L1);
    m_isNew = !QFile::exists(folder() + "/settings.json"_L1);
    const QJsonObject from = readObject(folder() + "/settings.json"_L1);
    const Settings usual;
    const auto flag = [&from](const char *name, bool otherwise) {
        return from.value(QLatin1StringView(name)).toBool(otherwise);
    };
    const QString mode = from.value("mode"_L1).toString();
    settings.mode = mode == "light"_L1  ? Theme::Mode::Light
                    : mode == "dark"_L1 ? Theme::Mode::Dark
                                        : Theme::Mode::Auto;
    settings.theme = from.value("theme"_L1).toString(Theme::names().constFirst());
    settings.accent = QColor::fromString(from.value("accent"_L1).toString());
    settings.paneStyle = from.value("paneStyle"_L1).toString() == "painted"_L1
                             ? Theme::PaneStyle::Painted
                             : Theme::PaneStyle::Outline;
    settings.zoom = from.value("zoom"_L1).toInt(usual.zoom);
    settings.dateFormat = from.value("dateFormat"_L1).toString();
    settings.hiddenShown = flag("hiddenShown", usual.hiddenShown);
    settings.striped = flag("striped", usual.striped);
    settings.pictures = flag("pictures", usual.pictures);
    settings.tabStripAlways = flag("tabStripAlways", usual.tabStripAlways);
    settings.restoreTabs = flag("restoreTabs", usual.restoreTabs);
    settings.placesShown = flag("placesShown", usual.placesShown);
    settings.inspectorShown = flag("inspectorShown", usual.inspectorShown);
    settings.recentShown = flag("recentShown", usual.recentShown);
    settings.askBeforeCopy = flag("askBeforeCopy", usual.askBeforeCopy);
    settings.askBeforeTrash = flag("askBeforeTrash", usual.askBeforeTrash);
    settings.showDone = flag("showDone", usual.showDone);
    settings.archivesOpened = flag("archivesOpened", usual.archivesOpened);
    settings.playsAtOnce = flag("playsAtOnce", usual.playsAtOnce);
    settings.sizesCounted = flag("sizesCounted", usual.sizesCounted);
    settings.readmeShown = flag("readmeShown", usual.readmeShown);
    settings.checkCopies = qBound(0, from.value("checkCopies"_L1).toInt(usual.checkCopies), 2);
    settings.leaveOut = from.value("leaveOut"_L1).toString(usual.leaveOut);
    settings.packFormat = from.value("packFormat"_L1).toInt(usual.packFormat);
    settings.packLevel = from.value("packLevel"_L1).toInt(usual.packLevel);
    settings.packToOther = flag("packToOther", usual.packToOther);
    settings.editor = from.value("editor"_L1).toString();
    settings.recognizedLanguages = from.value("recognizedLanguages"_L1).toString();
    settings.pictureFormat = from.value("pictureFormat"_L1).toInt(settings.pictureFormat);
    settings.pictureQuality = from.value("pictureQuality"_L1).toInt(settings.pictureQuality);
    settings.pictureSize = from.value("pictureSize"_L1).toInt(settings.pictureSize);
    settings.pictureLeavesOut = from.value("pictureLeavesOut"_L1).toBool();
    settings.picturesToOther = from.value("picturesToOther"_L1).toBool();
    settings.pdfToOther = from.value("pdfToOther"_L1).toBool();
    settings.pdfFineness = from.value("pdfFineness"_L1).toInt(settings.pdfFineness);
    for (const QJsonValue one : from.value("shareOrder"_L1).toArray())
        settings.shareOrder << one.toString();
    settings.vault = from.value("vault"_L1).toString();
    settings.vaultFolder = from.value("vaultFolder"_L1).toString();
    settings.openInObsidian = flag("openInObsidian", usual.openInObsidian);
    settings.terminalShell = from.value("terminalShell"_L1).toString();
    settings.terminalFont = from.value("terminalFont"_L1).toString();
    settings.terminalFontSize =
        qBound(6, from.value("terminalFontSize"_L1).toInt(usual.terminalFontSize), 72);
    settings.terminalHistory =
        qBound(0, from.value("terminalHistory"_L1).toInt(usual.terminalHistory), 1'000'000);
    if (from.contains("favorites"_L1)) {
        for (const QJsonValue &value : from.value("favorites"_L1).toArray()) {
            const QJsonObject favorite = value.toObject();
            const QByteArray path = decoded(favorite.value("path"_L1).toString());
            if (path.startsWith('/'))
                settings.favorites.append({path, favorite.value("name"_L1).toString()});
        }
    } else {
        settings.favorites = usualFavorites();
    }
    for (const QJsonValue &value : from.value("servers"_L1).toArray()) {
        const QString address = value["address"_L1].toString();
        if (!address.isEmpty())
            settings.servers.append({address, value["name"_L1].toString()});
    }
    for (const QJsonValue &value : from.value("workspaces"_L1).toArray())
        settings.workspaces.append({value.toObject().value("name"_L1).toString(),
                                    value.toObject().value("view"_L1).toObject()});
    for (const QJsonValue &value : from.value("shelf"_L1).toArray()) {
        ShelfSection section{value["name"_L1].toString(), value["folded"_L1].toBool(), {}};
        for (const QJsonValue &item : value["paths"_L1].toArray())
            if (const QByteArray path = decoded(item.toString()); path.startsWith('/'))
                section.paths.append(path);
        settings.shelf.append(section);
    }
    for (const QJsonValue &value : from.value("toolbar"_L1).toArray())
        settings.toolbar.append(value.toString());
    settings.shelfShown = flag("shelfShown", usual.shelfShown);
    settings.shelfAtEdge = flag("shelfAtEdge", usual.shelfAtEdge);
    settings.keySet = from.value("keySet"_L1) == "desktop"_L1 ? KeySet::Desktop : KeySet::Commander;
    const QJsonObject keys = from.value("keys"_L1).toObject();
    for (auto it = keys.begin(); it != keys.end(); ++it) {
        QStringList texts;
        for (const QJsonValue &key : it.value().toArray())
            texts << key.toString();
        settings.keys.insert(it.key(), texts);
    }
}

void Store::save() {
    m_unsaved = true;
    m_later.start();
}

void Store::saveNow() {
    m_later.stop();
    m_unsaved = false;
    QDir().mkpath(folder());
    QFile::setPermissions(folder(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

    QJsonArray favorites;
    for (const Favorite &favorite : std::as_const(settings.favorites))
        favorites.append(
            QJsonObject{{u"path"_s, encoded(favorite.path)}, {u"name"_s, favorite.name}});
    QJsonArray servers;
    for (const Server &server : std::as_const(settings.servers))
        servers.append(QJsonObject{{u"address"_s, server.address}, {u"name"_s, server.name}});
    QJsonArray workspaces;
    for (const Workspace &workspace : std::as_const(settings.workspaces))
        workspaces.append(QJsonObject{{u"name"_s, workspace.name}, {u"view"_s, workspace.view}});
    QJsonArray shelf;
    for (const ShelfSection &section : std::as_const(settings.shelf)) {
        QJsonArray paths;
        for (const QByteArray &path : section.paths)
            paths.append(encoded(path));
        shelf.append(QJsonObject{
            {u"name"_s, section.name}, {u"folded"_s, section.folded}, {u"paths"_s, paths}});
    }
    QJsonObject keys;
    for (auto it = settings.keys.cbegin(); it != settings.keys.cend(); ++it)
        keys.insert(it.key(), QJsonArray::fromStringList(it.value()));
    const QJsonObject to{
        {u"mode"_s, settings.mode == Theme::Mode::Light  ? u"light"_s
                    : settings.mode == Theme::Mode::Dark ? u"dark"_s
                                                         : u"auto"_s},
        {u"theme"_s, settings.theme},
        {u"accent"_s, settings.accent.isValid() ? settings.accent.name() : QString()},
        {u"paneStyle"_s,
         settings.paneStyle == Theme::PaneStyle::Painted ? u"painted"_s : u"outline"_s},
        {u"zoom"_s, settings.zoom},
        {u"dateFormat"_s, settings.dateFormat},
        {u"hiddenShown"_s, settings.hiddenShown},
        {u"striped"_s, settings.striped},
        {u"pictures"_s, settings.pictures},
        {u"tabStripAlways"_s, settings.tabStripAlways},
        {u"restoreTabs"_s, settings.restoreTabs},
        {u"placesShown"_s, settings.placesShown},
        {u"inspectorShown"_s, settings.inspectorShown},
        {u"recentShown"_s, settings.recentShown},
        {u"askBeforeCopy"_s, settings.askBeforeCopy},
        {u"askBeforeTrash"_s, settings.askBeforeTrash},
        {u"showDone"_s, settings.showDone},
        {u"archivesOpened"_s, settings.archivesOpened},
        {u"playsAtOnce"_s, settings.playsAtOnce},
        {u"sizesCounted"_s, settings.sizesCounted},
        {u"readmeShown"_s, settings.readmeShown},
        {u"checkCopies"_s, settings.checkCopies},
        {u"leaveOut"_s, settings.leaveOut},
        {u"packFormat"_s, settings.packFormat},
        {u"packLevel"_s, settings.packLevel},
        {u"packToOther"_s, settings.packToOther},
        {u"editor"_s, settings.editor},
        {u"recognizedLanguages"_s, settings.recognizedLanguages},
        {u"pictureFormat"_s, settings.pictureFormat},
        {u"pictureQuality"_s, settings.pictureQuality},
        {u"pictureSize"_s, settings.pictureSize},
        {u"pictureLeavesOut"_s, settings.pictureLeavesOut},
        {u"picturesToOther"_s, settings.picturesToOther},
        {u"pdfToOther"_s, settings.pdfToOther},
        {u"pdfFineness"_s, settings.pdfFineness},
        {u"shareOrder"_s, QJsonArray::fromStringList(settings.shareOrder)},
        {u"vault"_s, settings.vault},
        {u"vaultFolder"_s, settings.vaultFolder},
        {u"openInObsidian"_s, settings.openInObsidian},
        {u"terminalShell"_s, settings.terminalShell},
        {u"terminalFont"_s, settings.terminalFont},
        {u"terminalFontSize"_s, settings.terminalFontSize},
        {u"terminalHistory"_s, settings.terminalHistory},
        {u"favorites"_s, favorites},
        {u"servers"_s, servers},
        {u"workspaces"_s, workspaces},
        {u"shelf"_s, shelf},
        {u"shelfShown"_s, settings.shelfShown},
        {u"shelfAtEdge"_s, settings.shelfAtEdge},
        {u"toolbar"_s, QJsonArray::fromStringList(settings.toolbar)},
        {u"keySet"_s, settings.keySet == KeySet::Desktop ? u"desktop"_s : u"commander"_s},
        {u"keys"_s, keys},
    };
    writeObject(folder() + "/settings.json"_L1, to);
    writeObject(folder() + "/state.json"_L1, state);
}

void Store::applyLooks() const {
    Theme &theme = Theme::the();
    const QSignalBlocker blocker(theme);
    theme.setName(settings.theme);
    theme.setAccent(settings.accent);
    theme.setPaneStyle(settings.paneStyle);
    theme.setZoom(settings.zoom);
    setDateFormat(settings.dateFormat);
    theme.blockSignals(false);
    theme.setMode(settings.mode);
}
