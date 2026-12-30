/// Programs with GIO, which reads the entries of the menu like most desktops do.

// Before everything of Qt, for which "signals" is a word of its own.
#include <gio/gdesktopappinfo.h>
#include <gio/gio.h>

#include "apps.h"

#include "format.h"

#include <QFileInfo>
#include <QProcess>
#include <QSet>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace {

struct Unref {
    void operator()(gpointer object) const {
        if (object)
            g_object_unref(object);
    }
};
template<typename T> using Held = std::unique_ptr<T, Unref>;

QString messageOf(GError *error) {
    const QString text = error ? QString::fromUtf8(error->message) : QString();
    g_clear_error(&error);
    return text;
}

QIcon iconOf(GAppInfo *info) {
    GIcon *icon = g_app_info_get_icon(info);
    if (!icon)
        return {};
    if (G_IS_THEMED_ICON(icon)) {
        const char *const *names = g_themed_icon_get_names(G_THEMED_ICON(icon));
        for (; names && *names; ++names) {
            const QString name = QString::fromUtf8(*names);
            if (QIcon found = QIcon::fromTheme(name); !found.isNull())
                return found;
            // Without a desktop Qt may not know any theme, but the icons are there.
            for (const char *folder :
                 {"scalable/apps/%1.svg", "256x256/apps/%1.png", "128x128/apps/%1.png",
                  "64x64/apps/%1.png", "48x48/apps/%1.png"})
                for (const QString &base : {u"/usr/share/icons/hicolor/"_s,
                                            u"/var/lib/flatpak/exports/share/icons/hicolor/"_s})
                    if (const QString path = base + QLatin1StringView(folder).arg(name);
                        QFileInfo::exists(path))
                        return QIcon(path);
        }
        return {};
    }
    if (G_IS_FILE_ICON(icon)) {
        gchar *path = g_file_get_path(g_file_icon_get_file(G_FILE_ICON(icon)));
        const QIcon found(QString::fromUtf8(path));
        g_free(path);
        return found;
    }
    return {};
}

/// The words of the command without the places for files: "gimp-3.0 %U" is only "gimp-3.0".
QStringList commandOf(GAppInfo *info) {
    QStringList words = QProcess::splitCommand(QString::fromUtf8(g_app_info_get_commandline(info)));
    words.removeIf([](const QString &word) {
        // Flatpak stands around the files with "@@".
        return word == "--"_L1 || word.startsWith("@@"_L1) ||
               (word.size() == 2 && word.startsWith(u'%'));
    });
    return words;
}

App appOf(GAppInfo *info) {
    App app;
    if (!info || !g_app_info_get_id(info))
        return app;
    app.id = g_app_info_get_id(info);
    app.name = QString::fromUtf8(g_app_info_get_display_name(info));
    if (G_IS_DESKTOP_APP_INFO(info))
        app.about =
            QString::fromUtf8(g_desktop_app_info_get_generic_name(G_DESKTOP_APP_INFO(info)));
    if (app.about.isEmpty())
        app.about = QString::fromUtf8(g_app_info_get_description(info));
    app.icon = iconOf(info);
    app.command = commandOf(info);
    return app;
}

/// The kind of a file by its name, and by its contents if the name says nothing.
QByteArray typeOf(const QByteArray &path) {
    const Held<GFile> file(g_file_new_for_path(path.constData()));
    const Held<GFileInfo> info(g_file_query_info(file.get(), G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
                                                 G_FILE_QUERY_INFO_NONE, nullptr, nullptr));
    return info ? QByteArray(g_file_info_get_content_type(info.get())) : QByteArray();
}

QList<App> listed(GList *list, bool onlyShown) {
    QList<App> apps;
    QSet<QByteArray> known;
    for (GList *one = list; one; one = one->next) {
        auto *info = static_cast<GAppInfo *>(one->data);
        if (onlyShown && !g_app_info_should_show(info))
            continue;
        const App app = appOf(info);
        if (app.isNull() || known.contains(app.id))
            continue;
        known.insert(app.id);
        apps.append(app);
    }
    g_list_free_full(list, g_object_unref);
    return apps;
}

std::unique_ptr<AppSystem> &system() {
    static std::unique_ptr<AppSystem> one = std::make_unique<AppSystem>();
    return one;
}

} // namespace

AppSystem &AppSystem::the() {
    return *system();
}

void AppSystem::set(std::unique_ptr<AppSystem> one) {
    system() = std::move(one);
}

QList<App> AppSystem::appsFor(const QByteArray &file) {
    const QByteArray type = typeOf(file);
    if (type.isEmpty())
        return {};
    QList<App> apps;
    const Held<GAppInfo> usual(g_app_info_get_default_for_type(type.constData(), FALSE));
    if (usual)
        apps.append(appOf(usual.get()));
    for (const App &app : listed(g_app_info_get_all_for_type(type.constData()), false))
        if (apps.isEmpty() || app.id != apps.constFirst().id)
            apps.append(app);
    return apps;
}

QList<App> AppSystem::all() {
    QList<App> apps = listed(g_app_info_get_all(), true);
    std::sort(apps.begin(), apps.end(), [](const App &one, const App &two) {
        return one.name.compare(two.name, Qt::CaseInsensitive) < 0;
    });
    return apps;
}

App AppSystem::forScheme(const QByteArray &scheme) {
    const Held<GAppInfo> info(g_app_info_get_default_for_uri_scheme(scheme.constData()));
    return appOf(info.get());
}

bool AppSystem::open(const App &app, const QList<QByteArray> &files, QString &problem) {
    const Held<GDesktopAppInfo> info(g_desktop_app_info_new(app.id.constData()));
    if (!info) {
        problem = app.name;
        return false;
    }
    GList *list = nullptr;
    for (const QByteArray &file : files)
        list = g_list_append(list, g_file_new_for_path(file.constData()));
    GError *error = nullptr;
    const bool started = g_app_info_launch(G_APP_INFO(info.get()), list, nullptr, &error);
    g_list_free_full(list, g_object_unref);
    problem = messageOf(error);
    return started;
}

bool AppSystem::start(const App &app, const QStringList &arguments) {
    return !app.command.isEmpty() &&
           QProcess::startDetached(app.command.constFirst(), app.command.sliced(1) + arguments);
}

bool AppSystem::makeUsual(const App &app, const QByteArray &file, QString &problem) {
    const QByteArray type = typeOf(file);
    const Held<GDesktopAppInfo> info(g_desktop_app_info_new(app.id.constData()));
    if (!info || type.isEmpty())
        return false;
    GError *error = nullptr;
    const bool done =
        g_app_info_set_as_default_for_type(G_APP_INFO(info.get()), type.constData(), &error);
    problem = messageOf(error);
    return done;
}
