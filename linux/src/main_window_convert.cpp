/// What the window does to make other files out of pictures and PDF files.

#include "main_window.h"

#include "checksums_dialog.h"
#include "file_work.h"
#include "format.h"
#include "notice.h"
#include "picture_files.h"
#include "pictures_dialog.h"
#include "shrink_dialog.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QThread>
#include <QThreadPool>

using namespace Qt::StringLiterals;

void MainWindow::addConvertCommands() {
    const QString file = tr("File");
    // Asked at every step of the cursor, so not about thousands of files.
    const auto areAll = [this](bool (*fits)(const QByteArray &)) {
        const Listing *listing = list()->listing();
        if (!listing || listing->marks().count > 2000)
            return false;
        const QList<QByteArray> files = chosenFiles();
        return !files.isEmpty() && std::all_of(files.cbegin(), files.cend(), fits);
    };
    m_commands
        .add(u"file.checksums"_s, file, tr("Checksums…"), Icon::CheckCircle, {},
             [this] { showChecksums(chosenFiles()); })
        .possible = [areAll] { return areAll([](const QByteArray &) { return true; }); };
    m_commands
        .add(u"file.convertPictures"_s, file, tr("Convert Pictures…"), Icon::Image, {},
             [this] { convertPictures(chosenFiles()); })
        .possible = [areAll] { return areAll(PictureFiles::isPicture); };
    m_commands
        .add(u"file.pdfPages"_s, file, tr("PDF Pages: Merge, Split, Turn…"), Icon::Pdf, {},
             [this] { openPdfPages(chosenFiles()); })
        .possible = [areAll] {
        return areAll([](const QByteArray &path) { return path.toLower().endsWith(".pdf"); });
    };
    m_commands
        .add(u"file.pdfShrink"_s, file, tr("Shrink PDF…"), Icon::Shrink, {},
             [this] { openPdfShrink(chosenFiles()); })
        .possible = m_commands.find(u"file.pdfPages"_s)->possible;
}

/// Says which files are new, offers to take that back, and goes to the first one if it is in the
/// pane where the person still is.
void MainWindow::tellAboutMade(const QList<Made> &made, const QByteArray &before) {
    QList<QByteArray> files;
    for (const Made &one : made)
        files << one.files;
    if (files.isEmpty())
        return;
    const QByteArray first = files.constFirst();
    if (active()->folder() == parentOf(first) && active()->list()->cursorPath() == before)
        active()->expectCursor(first);
    m_notice->show(files.size() == 1 ? tr("“%1” is ready").arg(readable(nameOf(first)))
                                     : tr("%1 files are ready").arg(formatCount(files.size())),
                   tr("Undo"), [this, files] {
                       if (!serverRootOf(files.constFirst()).isEmpty())
                           askToRemove(files);
                       else if (m_operations.trash(files) != 0)
                           transferStarted(files);
                   });
}

std::pair<QByteArray, QByteArray> MainWindow::placesForNew(const QList<QByteArray> &files) {
    // In an archive nothing can be written.
    const QByteArray here =
        active()->archive().isEmpty() ? parentOf(files.constFirst()) : QByteArray();
    const QByteArray there =
        other() == active() || !other()->archive().isEmpty() ? QByteArray() : other()->folder();
    if (here.isEmpty() && there.isEmpty())
        showProblem(this, tr("There is no place for the new files"),
                    tr("Nothing can be written into an archive. Open a folder in the other pane."));
    return {here, there};
}

void MainWindow::convertPictures(const QList<QByteArray> &files) {
    if (files.isEmpty())
        return;
    const auto [here, there] = placesForNew(files);
    if (here.isEmpty() && there.isEmpty())
        return;
    auto *dialog = new PicturesDialog(this, m_store.settings, files, here, there);
    connect(dialog, &PicturesDialog::chosen, this,
            [this](const QList<QByteArray> &chosen, const PictureFiles::Order &order,
                   const QByteArray &folder) {
                m_store.save();
                QList<FileWork::Task> tasks;
                for (const QByteArray &file : chosen)
                    tasks.append(
                        {file, [file, order, folder](const Archives::GoOn &goOn) {
                             Made made;
                             const QImage picture = PictureFiles::read(file, goOn, made.problem);
                             if (picture.isNull() || !goOn->load())
                                 return made;
                             const QByteArray bytes =
                                 PictureFiles::write(picture, order, made.problem);
                             if (bytes.isEmpty() || !goOn->load())
                                 return made;
                             // The date of a photograph says when it was taken.
                             const QByteArray path = writeNewFile(
                                 folder, stemOf(file), PictureFiles::endingOf(order.format), bytes,
                                 QFileInfo(readable(file)).lastModified(), made.problem);
                             if (!path.isEmpty())
                                 made.files << path;
                             return made;
                         }});
                // Some formats already use several threads for one picture, and each large one
                // takes a lot of memory.
                auto *work = new FileWork(this, tr("Converting Pictures"), tasks,
                                          qBound(1, QThread::idealThreadCount() / 4, 4));
                connect(work, &FileWork::finished, this,
                        [this, before = active()->list()->cursorPath()](const QList<Made> &made) {
                            tellAboutMade(made, before);
                        });
            });
    dialog->openHere();
}

/// Of one file, of several, or of those that a list of checksums names.
void MainWindow::showChecksums(const QList<QByteArray> &files) {
    if (files.isEmpty())
        return;
    const auto show = [this, here = active()->folder()](const QList<QByteArray> &chosen,
                                                        const QList<Checksums::Claim> &claims) {
        auto *dialog = new ChecksumsDialog(this, chosen, here, claims);
        connect(dialog, &ChecksumsDialog::save, this,
                [this, chosen](const QByteArray &list, const QString &stem, const QString &ending) {
                    const auto [near, away] = placesForNew(chosen);
                    const QByteArray folder = !near.isEmpty() && chosen.size() > 1
                                                  ? active()->folder()
                                              : near.isEmpty() ? away
                                                               : near;
                    if (folder.isEmpty())
                        return;
                    Made made;
                    const QByteArray path =
                        writeNewFile(folder, stem, ending, list, {}, made.problem);
                    if (path.isEmpty())
                        return showProblem(this, tr("The file cannot be written"), made.problem);
                    made.files << path;
                    tellAboutMade({made}, active()->list()->cursorPath());
                });
        dialog->openHere();
    };
    const QByteArray first = files.constFirst();
    if (files.size() > 1 || !Checksums::isList(first))
        return show(files, {});
    QThreadPool::globalInstance()->start([self = QPointer(this), first, show] {
        const QList<Checksums::Claim> claims = Checksums::readList(first);
        QList<QByteArray> named;
        for (const Checksums::Claim &claim : claims)
            named << (claim.path.startsWith('/') ? claim.path
                                                 : joined(parentOf(first), claim.path));
        QMetaObject::invokeMethod(
            qApp,
            [self, first, show, claims, named] {
                if (self && !Dialog::isAnyOpen())
                    show(named.isEmpty() ? QList{first} : named, claims);
            },
            Qt::QueuedConnection);
    });
}

void MainWindow::openPdfFiles(
    const QList<QByteArray> &files, PdfOpening::Keeps keeps,
    std::function<void(const PdfFiles &files, const QStringList &problems)> then) {
    auto *opening = new PdfOpening(this, files, keeps);
    connect(opening, &PdfOpening::finished, this,
            [this, then = std::move(then)](const PdfFiles &opened, const QStringList &problems) {
                if (!opened.isEmpty())
                    then(opened, problems);
                else if (!problems.isEmpty())
                    showProblem(this, tr("These pages cannot be read"), problems.join(u'\n'));
            });
}

void MainWindow::openPdfPages(const QList<QByteArray> &files) {
    if (files.isEmpty())
        return;
    const auto places = placesForNew(files);
    if (places.first.isEmpty() && places.second.isEmpty())
        return;
    const auto keeps = PdfOpening::Keeps::All;
    openPdfFiles(files, keeps, [this, places](const PdfFiles &opened, const QStringList &problems) {
        auto *dialog =
            new PdfDialog(this, m_store.settings, opened, problems, places.first, places.second);
        connect(dialog, &PdfDialog::chosen, this,
                [this](const PdfFiles &sources, const PdfDialog::Order &order) {
                    QList<FileWork::Task> tasks;
                    for (qsizetype i = 0; i < order.files.size(); ++i)
                        tasks.append(pdfTask(order.folder, order.stems.at(i),
                                             [sources, pages = order.files.at(i)](
                                                 const Archives::GoOn &goOn, QString &problem) {
                                                 return makePdf(sources, pages, goOn, problem);
                                             }));
                    makePdfFiles(tr("Making PDF Files"), tasks);
                });
        dialog->openHere();
    });
}

namespace {
/// Nothing with a problem if it would not be smaller.
QByteArray smallerPdf(const std::shared_ptr<const PdfFile> &light, PdfFineness fineness,
                      const Archives::GoOn &goOn, QString &problem) {
    const PdfFile::Opened whole = light->raw() ? PdfFile::Opened{light, NC_OK, {}}
                                               : PdfFile::open(light->path(), light->password());
    problem = whole.problem;
    if (!whole.file)
        return {};
    const QByteArray bytes = shrinkPdf(*whole.file, fineness, goOn, problem).bytes;
    if (bytes.size() < QFileInfo(readable(whole.file->place())).size())
        return bytes;
    problem = QCoreApplication::translate("ShrinkDialog", "It cannot get smaller this way.");
    return {};
}
} // namespace

void MainWindow::openPdfShrink(const QList<QByteArray> &files) {
    if (files.isEmpty())
        return;
    const auto places = placesForNew(files);
    if (places.first.isEmpty() && places.second.isEmpty())
        return;
    const auto keeps = PdfOpening::Keeps::First;
    openPdfFiles(files, keeps, [this, places](const PdfFiles &opened, const QStringList &problems) {
        auto *dialog =
            new ShrinkDialog(this, m_store.settings, opened, problems, places.first, places.second);
        connect(dialog, &ShrinkDialog::chosen, this,
                [this](const PdfFiles &sources, const ShrinkDialog::Order &order) {
                    QList<FileWork::Task> tasks;
                    for (qsizetype i = 0; i < sources.size(); ++i) {
                        const auto make = [file = sources.at(i), fineness = order.fineness,
                                           ready = i == 0 ? order.ready : QByteArray()](
                                              const Archives::GoOn &goOn, QString &problem) {
                            return ready.isEmpty() ? smallerPdf(file, fineness, goOn, problem)
                                                   : ready;
                        };
                        FileWork::Task task = pdfTask(order.folder, order.stems.at(i), make);
                        task.source = sources.at(i)->path();
                        tasks.append(task);
                    }
                    // Each of them uses several threads.
                    makePdfFiles(tr("Shrinking PDF Files"), tasks, 1);
                });
        dialog->openHere();
    });
}

FileWork::Task MainWindow::pdfTask(const QByteArray &folder, const QString &stem, MakesPdf make) {
    return {joined(folder, (stem + u".pdf"_s).toUtf8()),
            [folder, stem, make = std::move(make)](const Archives::GoOn &goOn) {
                Made made;
                const QByteArray bytes = make(goOn, made.problem);
                if (bytes.isEmpty())
                    return made;
                const QByteArray path =
                    writeNewFile(folder, stem, u".pdf"_s, bytes, {}, made.problem);
                if (!path.isEmpty())
                    made.files << path;
                return made;
            }};
}

void MainWindow::makePdfFiles(const QString &title, const QList<FileWork::Task> &tasks,
                              int atOnce) {
    m_store.save();
    auto *work = new FileWork(this, title, tasks, atOnce);
    connect(work, &FileWork::finished, this,
            [this, before = active()->list()->cursorPath()](const QList<Made> &made) {
                tellAboutMade(made, before);
            });
}
