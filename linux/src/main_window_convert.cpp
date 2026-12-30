/// What the window does to make other files out of pictures and PDF files.

#include "main_window.h"

#include "file_work.h"
#include "format.h"
#include "notice.h"
#include "picture_files.h"
#include "pictures_dialog.h"

#include <QFileInfo>
#include <QThread>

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
        .add(u"file.convertPictures"_s, file, tr("Convert Pictures…"), Icon::Image, {},
             [this] { convertPictures(chosenFiles()); })
        .possible = [areAll] { return areAll(PictureFiles::isPicture); };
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

void MainWindow::convertPictures(const QList<QByteArray> &files) {
    if (files.isEmpty())
        return;
    // In an archive nothing can be written.
    const auto writable = [](Pane *pane) {
        return pane->archive().isEmpty() ? pane->folder() : QByteArray();
    };
    const QByteArray here =
        active()->archive().isEmpty() ? parentOf(files.constFirst()) : QByteArray();
    const QByteArray there = other() == active() ? QByteArray() : writable(other());
    if (here.isEmpty() && there.isEmpty()) {
        showProblem(this, tr("There is no place for the new files"),
                    tr("Nothing can be written into an archive. Open a folder in the other pane."));
        return;
    }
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
