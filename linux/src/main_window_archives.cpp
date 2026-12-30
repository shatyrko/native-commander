/// What the window does with archives: looking into them, taking files out, and making new ones.

#include "main_window.h"

#include "archive_dialogs.h"
#include "archives.h"
#include "file_panel.h"
#include "files_outside.h"
#include "format.h"
#include "notice.h"
#include "thumbnails.h"

#include <QFuture>
#include <QPromise>
#include <QThreadPool>

using namespace Qt::StringLiterals;
using Transfer = Operations::Transfer;

namespace {
/// A larger file in an archive has to be copied out before a program can open it.
constexpr quint64 mostOpened = quint64(2) * 1024 * 1024 * 1024;
/// What takes longer than this is mentioned.
constexpr int slowOpening = 400;
} // namespace

MainWindow::~MainWindow() {
    // The panel that has the keys says that it loses them. It has to say so while there is somebody
    // to hear it.
    hide();
    if (m_takingOut)
        *m_takingOut = false;
}

void MainWindow::addArchiveCommands() {
    const QString file = tr("File");
    const auto archives = [this] { return !chosenArchives().isEmpty(); };
    m_commands
        .add(u"archive.create"_s, file, tr("Create Archive…"), Icon::Archive, u"Alt+F5"_s,
             [this] { createArchive(); })
        .possible = [this] {
        const Listing *listing = list()->listing();
        return listing && (list()->cursor() || listing->marks().count > 0);
    };
    m_commands
        .add(u"archive.extract"_s, file, tr("Extract to Other Pane"), Icon::Archive, u"Alt+F9"_s,
             [this] {
                 transfer(Transfer::Unpack, chosenArchives(), folderForCopies(),
                          m_store.settings.askBeforeCopy);
             })
        .possible = archives;
    m_commands
        .add(u"archive.extractHere"_s, file, tr("Extract Here"), Icon::Archive, u"Alt+Shift+F9"_s,
             [this] { startQuietly(Transfer::Unpack, chosenArchives(), active()->folder()); })
        .possible = archives;
    m_commands
        .add(u"file.openOutside"_s, file, tr("Open in Default Application"), Icon::Go, {},
             [this] { openFile(joined(active()->folder(), list()->cursorPath())); })
        .possible = [this] {
        const auto row =
            list()->cursor() ? list()->listing()->entry(*list()->cursor()) : std::nullopt;
        return row && !isFolderLike(*row);
    };
}

/// Where a copy goes when nobody says anything else. With a single pane that shows an archive this
/// is the folder in which the archive lies.
QByteArray MainWindow::folderForCopies() const {
    const QByteArray archive = other() == active() ? active()->archive() : QByteArray();
    return archive.isEmpty() ? other()->folder() : parentOf(archive);
}

/// The selected files if all of them are archives by their names.
QList<QByteArray> MainWindow::chosenArchives() const {
    const Listing *listing = list()->listing();
    // Of an archive in an archive nothing can be read before it is taken out.
    if (!listing || list()->isChoicePacked())
        return {};
    const auto isArchive = [listing](uint32_t id) {
        const auto row = listing->entry(id);
        return row && !isFolderLike(*row) && Archives::isName(exactName(*row));
    };
    if (listing->marks().count > 0) {
        const QList<uint32_t> chosen = listing->chosen();
        if (!std::all_of(chosen.cbegin(), chosen.cend(), isArchive))
            return {};
    } else if (!list()->cursor() || !isArchive(*list()->cursor())) {
        return {};
    }
    return list()->chosenPaths();
}

void MainWindow::createArchive() {
    const QList<QByteArray> sources = list()->chosenPaths();
    if (sources.isEmpty())
        return;
    const bool second = !m_onePane && other() != active() && other()->archive().isEmpty();
    auto *dialog = new PackDialog(this, m_operations, m_store.settings, sources, active()->folder(),
                                  second ? other()->folder() : QByteArray());
    connect(dialog, &PackDialog::started, this,
            [this, sources](quint64 job, const QByteArray &folder) {
                m_store.save();
                for (Pane *pane : {active(), other()})
                    if (pane->folder() == folder && !m_packing.contains(job))
                        m_packing.insert(job, {pane, pane->list()->cursorPath()});
                transferStarted(sources);
            });
    dialog->openHere();
}

/// Shows where the new archive is, unless the person has gone on to something else meanwhile.
void MainWindow::archiveMade(const Operations::Job &job) {
    const auto [pane, cursor] = m_packing.take(job.id);
    if (pane && !job.created.isEmpty() && pane->list()->cursorPath() == cursor)
        pane->expectCursor(job.created.constFirst());
}

/// Asks for the password of an archive. Afterwards everything that is shown of it is read again.
void MainWindow::unlock(const QByteArray &path, std::function<void()> unlocked) {
    askForPassword(this, path, [this, unlocked = std::move(unlocked)] {
        Thumbnails::the().tryAgain();
        for (Pane *pane : std::as_const(m_panes))
            pane->list()->viewport()->update();
        lookBeside();
        unlocked();
    });
}

/// Says why another program did not get the files, because that one cannot know it.
void MainWindow::watchOutside(const FilesOutside *files) {
    connect(files, &FilesOutside::refused, this, [this](NcErrorCode code, const QString &problem) {
        const QByteArray archive = active()->archive();
        if (code == NC_ERROR_LOCKED && !archive.isEmpty())
            m_notice->show(tr("Another program can have this only after the password"),
                           tr("Enter It"), [this, archive] { unlock(archive, [] {}); });
        else if (code == NC_ERROR_LOCKED)
            m_notice->show(tr("Another program can have this only after the password"));
        else if (code == NC_ERROR_TOO_LARGE)
            m_notice->show(tr("Too large for another program. Copy it out of the archive first"));
        else if (code != NC_ERROR_STOPPED)
            m_notice->show(tr("Could not unpack it for the other program: %1").arg(problem));
    });
    connect(files, &FilesOutside::readyTooLate, this, [this] {
        m_notice->show(tr("Now it is unpacked, and the other program can have it"));
    });
}

/// Calls `run` with a file that other programs can read: the file itself, or a copy of one that is
/// in an archive.
void MainWindow::withFile(const QByteArray &path, std::function<void(const QByteArray &)> run) {
    if (!Archives::isInside(path)) {
        run(path);
        return;
    }
    // Only the last wish counts.
    if (m_takingOut)
        *m_takingOut = false;
    m_takingOut = std::make_shared<std::atomic<bool>>(true);
    const QString name = readable(nameOf(path));
    QTimer::singleShot(slowOpening, this, [this, name, goOn = m_takingOut] {
        if (goOn == m_takingOut)
            m_notice->show(tr("Unpacking “%1”…").arg(name));
    });
    auto promise = std::make_shared<QPromise<Archives::Taken>>();
    promise->future().then(this, [this, path, name, goOn = m_takingOut,
                                  run = std::move(run)](const Archives::Taken &taken) {
        if (goOn != m_takingOut)
            return;
        m_takingOut.reset();
        switch (taken.code) {
        case NC_OK:
            // The other program may need it longer than this window is open.
            Archives::keepCopies();
            run(taken.file);
            break;
        case NC_ERROR_LOCKED:
            unlock(path, [this, path, run] { withFile(path, run); });
            break;
        case NC_ERROR_TOO_LARGE:
            showProblem(this, tr("This file is too large to open it from an archive"),
                        tr("Copy “%1” out of the archive first.").arg(name));
            break;
        default:
            showProblem(this, tr("Could not unpack “%1”").arg(name), taken.problem);
        }
    });
    QThreadPool::globalInstance()->start([promise, path, goOn = m_takingOut] {
        promise->start();
        promise->addResult(Archives::takeOut(path, mostOpened, goOn));
        promise->finish();
    });
}
