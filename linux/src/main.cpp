#include "archives.h"
#include "benchmark.h"
#include "main_window.h"
#include "servers.h"
#include "stopwatch.h"
#include "store.h"
#include "thumbnails.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>

#include <cstdio>
#include <memory>

namespace {
QByteArray absolute(const QString &folder) {
    return QFile::encodeName(QDir::cleanPath(QDir(folder).absolutePath()));
}
} // namespace

int main(int argc, char *argv[]) {
    const Stopwatch sinceStart;
    // Before the application itself: a platform theme may talk to the desktop as soon as there is
    // one, and the desktop then remembers this program without its name.
    QApplication::setApplicationName(QStringLiteral("native-commander"));
    QApplication::setApplicationDisplayName(QStringLiteral("Native Commander"));
    QApplication::setApplicationVersion(QStringLiteral(NC_VERSION));
    QApplication::setDesktopFileName(QStringLiteral("native-commander"));
    QApplication app(argc, argv);
    tellCoreAboutLinks();

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("A file manager with two panes."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(
        QStringLiteral("folders"),
        QStringLiteral("One or two folders to show (default: those of the last time)."),
        QStringLiteral("[left [right]]"));
    const QCommandLineOption bench(
        QStringLiteral("bench"),
        QStringLiteral("Measure the window with this folder, print the result and quit."),
        QStringLiteral("folder"));
    const QCommandLineOption json(QStringLiteral("json"),
                                  QStringLiteral("Print the result of --bench as JSON."));
    const QCommandLineOption seconds(QStringLiteral("seconds"),
                                     QStringLiteral("How long --bench scrolls, twice (default 3)."),
                                     QStringLiteral("number"), QStringLiteral("3"));
    const QCommandLineOption screenshot(
        QStringLiteral("screenshot"),
        QStringLiteral("Save a picture of the filled window and quit."), QStringLiteral("file"));
    parser.addOptions({bench, json, seconds, screenshot});
    parser.process(app);

    std::unique_ptr<QTemporaryDir> ownFolder;
    if (parser.isSet(bench) || parser.isSet(screenshot)) {
        // A measurement must neither depend on the settings of the person nor change them.
        if (qEnvironmentVariableIsEmpty("NATIVE_COMMANDER_HOME")) {
            ownFolder = std::make_unique<QTemporaryDir>();
            qputenv("NATIVE_COMMANDER_HOME", QFile::encodeName(ownFolder->path()));
        }
    }
    Store store;
    store.applyLooks();
    Thumbnails::the().setFolder(Store::folder() + QStringLiteral("/pictures"));
    Archives::removeOldCopies();
    // Folders that were packed to send them.
    QDir(Store::folder() + QLatin1StringView("/shared")).removeRecursively();
    QObject::connect(&app, &QObject::destroyed, [] { Archives::removeCopies(); });
    MainWindow window(store);
    window.show();

    std::unique_ptr<Benchmark> benchmark;
    if (parser.isSet(bench)) {
        Benchmark::Options options;
        options.folder = absolute(parser.value(bench));
        options.json = parser.isSet(json);
        options.scrollSeconds = qBound(0.5, parser.value(seconds).toDouble(), 20.0);
        benchmark = std::make_unique<Benchmark>(window, options, sinceStart);
        benchmark->start();
        return QApplication::exec();
    }

    if (parser.isSet(screenshot)) {
        const QString file = parser.value(screenshot);
        QObject::connect(
            window.pane(0), &Pane::opened, &window, [&window, file](const QString &error) {
                // The other pane, the disks and the icons need a moment, too.
                QTimer::singleShot(500, &window, [&window, file, error] {
                    const bool saved = window.grab().save(file);
                    if (!saved)
                        std::fprintf(stderr, "native-commander: the picture could not be saved\n");
                    QApplication::exit(saved && error.isEmpty() ? 0 : 1);
                });
            });
    }
    const QStringList folders = parser.positionalArguments();
    window.start(folders.isEmpty() ? QByteArray() : absolute(folders.at(0)),
                 folders.size() < 2 ? QByteArray() : absolute(folders.at(1)));
    if (store.isNew() && !parser.isSet(screenshot))
        window.askForKeys();
    return QApplication::exec();
}
