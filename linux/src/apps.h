#pragma once

#include <QByteArray>
#include <QIcon>
#include <QList>
#include <QString>

#include <memory>

/// A program of this computer, as its entry in the menu of the desktop describes it.
struct App {
    QByteArray id; ///< Such as "org.gimp.GIMP.desktop".
    QString name;
    QString about; ///< A few words, such as "Image Editor".
    QIcon icon;
    /// How it is started, without the places for files.
    QStringList command;

    bool isNull() const { return id.isEmpty(); }
};

/// The programs of this computer, and how files get to them. Tests put something else in its
/// place, because they must not start programs of the person.
class AppSystem {
public:
    virtual ~AppSystem() = default;

    /// Those that say they can open such a file. The first one is what opens it otherwise.
    virtual QList<App> appsFor(const QByteArray &file);
    /// All that are in the menu, by name.
    virtual QList<App> all();
    /// The one for these addresses, such as "mailto".
    virtual App forScheme(const QByteArray &scheme);
    /// False if it did not start; `problem` then says why.
    virtual bool open(const App &app, const QList<QByteArray> &files, QString &problem);
    /// Starts it with these words behind its own.
    virtual bool start(const App &app, const QStringList &arguments);
    /// From now on it opens all files of this kind.
    virtual bool makeUsual(const App &app, const QByteArray &file, QString &problem);

    static AppSystem &the();
    static void set(std::unique_ptr<AppSystem> system);
};
