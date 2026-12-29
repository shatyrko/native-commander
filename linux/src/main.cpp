#include "benchmark.h"
#include "main_window.h"
#include "stopwatch.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QTimer>

#include <cstdio>
#include <memory>

int main(int argc, char *argv[]) {
    const Stopwatch sinceStart;
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("native-commander"));
    QApplication::setApplicationDisplayName(QStringLiteral("Native Commander"));
    QApplication::setApplicationVersion(QStringLiteral(NC_VERSION));
    QApplication::setDesktopFileName(QStringLiteral("native-commander"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Shows a folder. An early prototype."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("folder"),
                                 QStringLiteral("The folder to show (default: home)."));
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

    const QStringList folders = parser.positionalArguments();
    const QString folder = folders.isEmpty() ? QDir::homePath() : folders.first();
    MainWindow window;
    window.show();

    std::unique_ptr<Benchmark> benchmark;
    if (parser.isSet(bench)) {
        Benchmark::Options options;
        options.folder = QFile::encodeName(QDir(parser.value(bench)).absolutePath());
        options.json = parser.isSet(json);
        options.scrollSeconds = qBound(0.5, parser.value(seconds).toDouble(), 20.0);
        benchmark = std::make_unique<Benchmark>(window, options, sinceStart);
        benchmark->start();
        return QApplication::exec();
    }

    if (parser.isSet(screenshot)) {
        const QString file = parser.value(screenshot);
        QObject::connect(
            &window, &MainWindow::opened, &window, [&window, file](const QString &error) {
                QTimer::singleShot(0, &window, [&window, file, error] {
                    const bool saved = window.grab().save(file);
                    if (!saved)
                        std::fprintf(stderr, "native-commander: the picture could not be saved\n");
                    QApplication::exit(saved && error.isEmpty() ? 0 : 1);
                });
            });
    }
    window.openFolder(QFile::encodeName(QDir(folder).absolutePath()));
    return QApplication::exec();
}
