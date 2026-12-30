// What the window does with files: copying, moving, names, the trash, the clipboard and the jobs.
// The rest of MainWindow is in main_window.cpp.

#include "main_window.h"

#include "archive_dialogs.h"
#include "archives.h"
#include "clipboard.h"
#include "comparison_dialog.h"
#include "conflicts_dialog.h"
#include "copy_dialog.h"
#include "dialog.h"
#include "file_panel.h"
#include "files_outside.h"
#include "format.h"
#include "history_window.h"
#include "job_panel.h"
#include "menu.h"
#include "notice.h"
#include "permissions_dialog.h"
#include "shelf.h"
#include "theme.h"

#include <QApplication>
#include <QClipboard>
#include <QFuture>
#include <QPromise>
#include <QThreadPool>

using namespace Qt::StringLiterals;
using Transfer = Operations::Transfer;

namespace {

/// `path` inside of `folder`, or nothing if it is elsewhere.
QByteArray insideOf(const QByteArray &folder, const QByteArray &path) {
    const QByteArray start = joined(folder, "x").chopped(1);
    return path.startsWith(start) ? path.sliced(start.size()) : QByteArray();
}

QString firstNames(const QList<QByteArray> &paths) {
    return paths.size() == 1 ? u"“%1”"_s.arg(readable(nameOf(paths.constFirst())))
                             : MainWindow::tr("%1 items").arg(formatCount(paths.size()));
}

QStringList readableNames(const QList<QByteArray> &paths) {
    QStringList names;
    for (const QByteArray &path : paths)
        names << readable(nameOf(path));
    return names;
}

} // namespace

void MainWindow::addOperationCommands() {
    const QString file = tr("File");
    const auto chosen = [this] {
        const Listing *listing = list()->listing();
        return listing && (list()->cursor() || listing->marks().count > 0);
    };
    m_commands
        .add(u"file.copy"_s, file, tr("Copy to Other Pane"), Icon::Copy, u"F5"_s,
             [this] {
                 transfer(Transfer::Copy, list()->chosenPaths(), folderForCopies(),
                          m_store.settings.askBeforeCopy);
             })
        .possible = chosen;
    m_commands
        .add(u"file.copyHere"_s, file, tr("Copy with New Name"), Icon::Copy, u"Shift+F5"_s,
             [this] { transfer(Transfer::Copy, list()->chosenPaths(), active()->folder(), true); })
        .possible = chosen;
    m_commands
        .add(u"file.move"_s, file, tr("Move to Other Pane"), Icon::Move, u"F6"_s,
             [this] {
                 transfer(Transfer::Move, list()->chosenPaths(), other()->folder(),
                          m_store.settings.askBeforeCopy);
             })
        .possible = chosen;
    m_commands
        .add(u"file.rename"_s, file, tr("Rename"), Icon::Rename, u"F2 Shift+F6 Ctrl+M"_s,
             [this] { list()->startRename(); })
        .possible = [this] { return list()->cursor().has_value(); };
    m_commands
        .add(u"file.permissions"_s, file, tr("Permissions…"), Icon::Lock, {},
             [this] { askForPermissions(this, m_operations, list()->chosenPaths()); })
        .possible = chosen;
    m_commands
        .add(u"file.compare"_s, file, tr("Compare Folders…"), Icon::TwoPanes, u"Ctrl+Shift+F2"_s,
             [this] { compareFolders(); })
        .possible = [this] { return active() != other(); };
    m_commands.add(u"file.newFolder"_s, file, tr("New Folder…"), Icon::FolderPlus, u"F7"_s,
                   [this] { askForNewFolder(active()); });
    m_commands.add(u"file.newFolderInOther"_s, file, tr("New Folder in Other Pane…"),
                   Icon::FolderPlus, u"Shift+F7"_s, [this] { askForNewFolder(other()); });
    m_commands.add(u"file.newFile"_s, file, tr("New File…"), Icon::FilePlus, u"Shift+F4"_s,
                   [this] { askForNewFile(); });
    m_commands
        .add(u"file.trash"_s, file, tr("Move to Trash"), Icon::Trash, u"F8 Del"_s,
             [this] { trash(list()->chosenPaths()); })
        .possible = chosen;
    m_commands
        .add(u"file.delete"_s, file, tr("Delete Permanently…"), Icon::Trash,
             u"Shift+Del Shift+F8"_s, [this] { askToRemove(list()->chosenPaths()); })
        .possible = chosen;

    const QString edit = tr("Edit");
    m_commands
        .add(u"edit.undo"_s, edit, tr("Undo"), Icon::Undo, u"Ctrl+Z"_s,
             [this] {
                 if (m_operations.undo() == 0)
                     m_notice->show(tr("There is nothing to undo"));
             })
        .possible = [this] { return m_canUndo; };
    m_commands
        .add(u"edit.redo"_s, edit, tr("Redo"), Icon::Redo, u"Ctrl+Shift+Z Ctrl+Y"_s,
             [this] {
                 if (m_operations.redo() == 0)
                     m_notice->show(tr("There is nothing to redo"));
             })
        .possible = [this] { return m_canRedo; };
    m_commands.add(u"edit.history"_s, edit, tr("History…"), Icon::Clock, u"Ctrl+Alt+Z"_s, [this] {
        auto *history = new HistoryWindow(this, m_operations);
        connect(history->list(), &HistoryList::folderWanted, this,
                [this](const QByteArray &folder, const QByteArray &name) {
                    active()->open(folder, name);
                });
        history->open(history->list());
    });
    m_commands
        .add(u"edit.copy"_s, edit, tr("Copy"), Icon::Copy, u"Ctrl+C Ctrl+Ins"_s,
             [this] { putOnClipboard(list()->chosenPaths(), false, list()->isChoicePacked()); })
        .possible = chosen;
    m_commands
        .add(u"edit.cut"_s, edit, tr("Cut"), Icon::Cut, u"Ctrl+X"_s,
             [this] { putOnClipboard(list()->chosenPaths(), true, list()->isChoicePacked()); })
        .possible = chosen;
    m_commands
        .add(u"edit.paste"_s, edit, tr("Paste"), Icon::Paste, u"Ctrl+V Shift+Ins"_s,
             [this] { paste(); })
        .possible = [] { return hasFilesOnClipboard() || hasContentsOnClipboard(); };

    addArchiveCommands();
    addDocumentCommands();
    addShareCommands();
    addConvertCommands();
    // Nothing can be changed in an archive.
    const auto chosenHere = [this] { return list()->isChoicePacked(); };
    const auto here = [this] { return !active()->archive().isEmpty(); };
    const auto there = [this] { return other() != active() && !other()->archive().isEmpty(); };
    const auto keepOut = [this](const QString &id, const std::function<bool()> &isPacked) {
        Command *command = m_commands.find(id);
        command->possible = [isPacked, before = command->possible] {
            return !isPacked() && (!before || before());
        };
        command->reason = [isPacked, before = command->reason] {
            return isPacked() ? tr("Files inside an archive cannot be changed")
                   : before   ? before()
                              : QString();
        };
    };
    for (const QString &id : {u"file.move"_s, u"file.rename"_s, u"file.trash"_s, u"file.delete"_s,
                              u"edit.cut"_s, u"archive.create"_s, u"file.permissions"_s})
        keepOut(id, chosenHere);
    for (const QString &id :
         {u"file.copyHere"_s, u"file.newFolder"_s, u"file.newFile"_s, u"edit.paste"_s})
        keepOut(id, here);
    for (const QString &id :
         {u"file.copy"_s, u"file.move"_s, u"file.newFolderInOther"_s, u"archive.extract"_s})
        keepOut(id, there);

    m_commands
        .add(u"view.jobs"_s, tr("View"), tr("Jobs"), Icon::List, u"Ctrl+J"_s,
             [this] { showJobs(); })
        .on = [this] { return !m_jobPanel.isNull(); };
}

void MainWindow::connectOperations() {
    connect(&m_operations, &Operations::changed, this, &MainWindow::operationsChanged);
    connect(&m_operations, &Operations::finished, this, &MainWindow::jobFinished);
    connect(&m_commands, &Commands::refused, this,
            [this](const QString &reason) { m_notice->show(reason); });
    connect(m_jobBar, &JobBar::usefulChanged, this, &MainWindow::place);
    connect(m_jobBar, &JobBar::clicked, this, &MainWindow::showJobs);
    connect(m_jobBar, &JobBar::answerWanted, this, &MainWindow::answerJob);
    connect(m_places, &Places::dropped, this, &MainWindow::filesDropped);
    // Another program may have taken the clipboard; then nothing is cut any more.
    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
        const FilesOnClipboard files = filesOnClipboard();
        const QSet<QByteArray> cut =
            files.cut ? QSet<QByteArray>(files.paths.cbegin(), files.paths.cend())
                      : QSet<QByteArray>();
        for (Pane *pane : m_panes)
            pane->list()->setCut(cut);
        m_toolbar->updateStates();
    });
}

// ---- Copying and moving ----

/// `ask`: show the plan first. Without it a window opens only if something has to be decided.
void MainWindow::transfer(Transfer kind, const QList<QByteArray> &sources,
                          const QByteArray &destination, bool ask) {
    if (sources.isEmpty())
        return;
    const bool sameFolder =
        std::all_of(sources.cbegin(), sources.cend(),
                    [&](const QByteArray &source) { return parentOf(source) == destination; });
    // Nobody sees where files go in these cases, so the plan is always shown.
    if (ask || sameFolder || m_onePane || paneCount() < 2) {
        auto *dialog = new CopyDialog(this, m_operations, kind, sources, destination,
                                      sameFolder && kind == Transfer::Copy, m_store.settings);
        connect(dialog, &CopyDialog::settingsChanged, this, [this] { m_store.save(); });
        connect(dialog, &CopyDialog::started, this,
                [this, kind, sources] { transferStarted(sources, kind == Transfer::Move); });
        dialog->openHere();
        return;
    }
    startQuietly(kind, sources, destination);
}

void MainWindow::startQuietly(Transfer kind, const QList<QByteArray> &sources,
                              const QByteArray &destination) {
    auto *start = new QuietStart(this, m_operations, kind, sources, destination, m_store.settings);
    connect(start, &QuietStart::started, this,
            [this, kind, sources] { transferStarted(sources, kind == Transfer::Move); });
}

/// The person goes on with other files meanwhile, so the marks are taken away now. What did not
/// work is marked again at the end; `Bring Back the Last Selection` brings back all of them.
void MainWindow::transferStarted(const QList<QByteArray> &sources, bool moves) {
    for (Pane *pane : std::as_const(m_panes)) {
        FileList *files = pane->list();
        if (files->listing() && files->listing()->marks().count > 0 &&
            files->chosenPaths() == sources)
            files->changeMarks([](Listing &listing) { listing.markAll(NC_UNMARK_ALL); });
    }
    if (moves)
        m_shelf->leaving(sources);
}

void MainWindow::filesDropped(const QList<QByteArray> &paths, const QByteArray &folder,
                              Qt::DropAction action) {
    startQuietly(action == Qt::MoveAction ? Transfer::Move : Transfer::Copy, paths, folder);
}

/// The folders of the two panes with everything in them. What is left is the pane that is before
/// the other one on the screen.
void MainWindow::compareFolders() {
    const int first = qMin(m_active, m_destination);
    const int second = qMax(m_active, m_destination);
    const QByteArray left = pane(first)->folder();
    const QByteArray right = pane(second)->folder();
    if (!Archives::of(left).isEmpty() || !Archives::of(right).isEmpty()) {
        m_notice->show(tr("Folders in an archive cannot be compared. Extract them first."));
        return;
    }
    if (left == right) {
        m_notice->show(tr("Both panes show the same folder. Open the other one beside it."));
        return;
    }
    auto *dialog =
        new ComparisonDialog(this, m_operations, m_store.settings, left, right, m_active == first);
    connect(dialog, &ComparisonDialog::removeWanted, this, &MainWindow::askToRemove);
    connect(dialog, &ComparisonDialog::showWanted, this,
            [this, first, second](Comparison::Hand hand, const QByteArray &path) {
                const int number = hand == Comparison::Hand::Left ? first : second;
                activate(number);
                pane(number)->reveal(path);
            });
    dialog->open();
}

void MainWindow::putOnClipboard(const QList<QByteArray> &paths, bool cut, bool packed) {
    if (paths.isEmpty())
        return;
    if (packed) {
        auto *outside = new FilesOutside(paths, FilesOutside::Way::Clipboard);
        watchOutside(outside);
        putFilesOnClipboard(paths, outside);
    } else {
        putFilesOnClipboard(paths, cut);
    }
    if (m_store.settings.showDone)
        m_notice->show(
            (cut ? tr("%1 will be moved when you paste") : tr("%1 copied to the clipboard"))
                .arg(firstNames(paths)));
}

void MainWindow::paste() {
    const FilesOnClipboard files = filesOnClipboard();
    const QByteArray folder = active()->folder();
    if (files.paths.isEmpty()) {
        pasteContents(folder);
        return;
    }
    if (files.cut) {
        // They are used up, and pasting them once more would only fail.
        QGuiApplication::clipboard()->clear();
        if (std::all_of(files.paths.cbegin(), files.paths.cend(),
                        [&](const QByteArray &path) { return parentOf(path) == folder; }))
            return;
    }
    startQuietly(files.cut ? Transfer::Move : Transfer::Copy, files.paths, folder);
}

/// A text or a picture becomes a file.
void MainWindow::pasteContents(const QByteArray &folder) {
    const ContentsOnClipboard contents = contentsOnClipboard();
    if (contents.isSecret) {
        m_notice->show(tr("The clipboard holds a password, which does not belong into a file"));
        return;
    }
    if (contents.isEmpty()) {
        m_notice->show(tr("There is nothing on the clipboard that could be a file"));
        return;
    }
    const auto write = [this, folder, name = contents.name](const QByteArray &bytes) {
        QString problem;
        if (m_operations.writeFile(folder, name, bytes, &problem) == 0)
            showProblem(this, tr("Could not create the file"), problem);
    };
    if (contents.picture.isNull()) {
        write(contents.bytes);
        return;
    }
    auto promise = std::make_shared<QPromise<QByteArray>>();
    promise->future().then(this, write);
    QThreadPool::globalInstance()->start([promise, picture = contents.picture] {
        promise->start();
        promise->addResult(pictureFile(picture));
        promise->finish();
    });
}

// ---- Names and new things ----

void MainWindow::rename(Pane *pane, const QByteArray &path, const QString &newName) {
    QString problem;
    const Operations::JobId job = m_operations.rename(path, newName.toUtf8(), &problem);
    if (job == 0) {
        showProblem(this, tr("Could not rename"), problem);
        return;
    }
    // The entry goes elsewhere in the order, and the cursor with it, unless the next name is
    // being changed already.
    const QByteArray after = joined(parentOf(path), newName.toUtf8());
    m_renames.insert(job, {path, after});
    QMetaObject::invokeMethod(
        this,
        [pane, after] {
            if (!pane->list()->isRenaming())
                pane->expectCursor(after);
        },
        Qt::QueuedConnection);
}

void MainWindow::askForNewFolder(Pane *pane) {
    const QByteArray folder = pane->folder();
    const auto check = [pane](const QString &text) -> QString {
        if (text.trimmed().isEmpty())
            return tr("Type a name");
        const QByteArray name = text.toUtf8();
        const Listing *listing = pane->list()->listing();
        if (!name.contains('/') && listing && listing->find(name))
            return tr("This name is already taken");
        return {};
    };
    const auto make = [this, pane, folder](const QString &text) {
        QString problem;
        QByteArray name = text.toUtf8();
        while (name.endsWith('/'))
            name.chop(1);
        if (m_operations.makeFolder(folder, name, &problem) == 0)
            showProblem(this, tr("Could not create the folder"), problem);
        else
            pane->expectCursor(joined(folder, name.left(name.indexOf('/'))));
    };
    askForText(this, tr("New Folder"), shownPath(folder), {}, tr("Create"), check, make,
               tr("Type a/b/c to create nested folders."));
}

void MainWindow::askForNewFile() {
    Pane *pane = active();
    const QByteArray folder = pane->folder();
    const auto check = [pane](const QString &text) -> QString {
        if (text.trimmed().isEmpty())
            return tr("Type a name");
        if (text.contains(u'/'))
            return tr("A name cannot contain /");
        const Listing *listing = pane->list()->listing();
        return listing && listing->find(text.toUtf8()) ? tr("This name is already taken")
                                                       : QString();
    };
    const auto make = [this, pane, folder](const QString &text) {
        QString problem;
        if (m_operations.makeFile(folder, text.toUtf8(), &problem) == 0)
            showProblem(this, tr("Could not create the file"), problem);
        else
            pane->expectCursor(joined(folder, text.toUtf8()));
    };
    askForText(this, tr("New File"), shownPath(folder), {}, tr("Create"), check, make);
}

// ---- Throwing away ----

void MainWindow::trash(const QList<QByteArray> &paths) {
    if (paths.isEmpty())
        return;
    if (!serverRootOf(paths.constFirst()).isEmpty()) {
        askToRemove(paths);
        return;
    }
    const auto go = [this, paths] {
        if (m_operations.trash(paths) != 0)
            transferStarted(paths);
    };
    if (!m_store.settings.askBeforeTrash) {
        go();
        return;
    }
    const QString title = paths.size() == 1
                              ? tr("Move this item to the trash?")
                              : tr("Move %1 items to the trash?").arg(formatCount(paths.size()));
    askToConfirm(this, title, {}, readableNames(paths), tr("Move to Trash"), Button::Kind::Main,
                 go);
}

void MainWindow::askToRemove(const QList<QByteArray> &paths) {
    if (paths.isEmpty())
        return;
    const QString title = paths.size() == 1
                              ? tr("Delete this item permanently?")
                              : tr("Delete %1 items permanently?").arg(formatCount(paths.size()));
    const QString text = serverRootOf(paths.constFirst()).isEmpty()
                             ? tr("This cannot be undone.")
                             : tr("A server has no trash. This cannot be undone.");
    askToConfirm(this, title, text, readableNames(paths), tr("Delete Permanently"),
                 Button::Kind::Danger, [this, paths] {
                     if (m_operations.remove(paths) != 0)
                         transferStarted(paths);
                 });
}

// ---- Jobs ----

void MainWindow::showJobs() {
    if (m_jobPanel) {
        m_jobPanel->done();
        return;
    }
    m_jobPanel = new JobPanel(this, m_operations);
    connect(m_jobPanel, &JobPanel::closed, this, [this] {
        m_jobPanel = nullptr;
        m_toolbar->updateStates();
    });
    JobList *jobs = m_jobPanel->list();
    connect(jobs, &JobList::answerWanted, this, [this](quint64 job) {
        m_jobPanel->done();
        answerJob(job);
    });
    connect(jobs, &JobList::folderWanted, this,
            [this](const QByteArray &folder, const QByteArray &file) {
                m_jobPanel->done();
                active()->open(folder, insideOf(folder, file));
            });
    connect(jobs, &JobList::unlockWanted, this, [this](quint64 job, const QByteArray &path) {
        m_jobPanel->done();
        askForPassword(this, path, [this, job] { m_operations.retryFailed(job); });
    });
    connect(jobs, &JobList::removeWanted, this, [this](const QList<QByteArray> &paths) {
        m_jobPanel->done();
        askToRemove(paths);
    });
    m_jobPanel->open(m_jobBar->isVisible() ? height() - m_jobBar->y() : px(6));
    m_toolbar->updateStates();
}

void MainWindow::answerJob(quint64 job) {
    ConflictsDialog::forJob(this, m_operations, job)->open();
}

/// Up to 20 times a second while something is going on.
void MainWindow::operationsChanged() {
    const bool canUndo = m_operations.undoLabel().has_value();
    const bool canRedo = m_operations.redoLabel().has_value();
    if (canUndo != m_canUndo || canRedo != m_canRedo) {
        m_canUndo = canUndo;
        m_canRedo = canRedo;
        m_toolbar->updateStates();
    }
    updateExpected();
}

/// Shows the files that are on their way in the lists of both panes.
void MainWindow::updateExpected() {
    for (Pane *pane : m_panes) {
        QList<ExpectedFile> files;
        if (!pane->showsFound())
            for (const Operations::Expected &one : m_operations.expectedIn(pane->folder()))
                files.append({one.name, one.folder, one.done});
        pane->list()->setExpected(files);
    }
}

void MainWindow::jobFinished(const Operations::Job &job) {
    using Kind = Operations::JobKind;
    using State = Operations::JobState;
    const bool failed = job.state == State::DoneWithFailures;
    const Operations::Failure *first = job.failures.isEmpty() ? nullptr : &job.failures.first();

    const auto [from, to] = m_renames.take(job.id);
    for (Pane *pane : m_panes) {
        if (!from.isEmpty() && !failed)
            pane->renamed(from, to);
        pane->lookAgain();
    }
    if (!from.isEmpty() && !failed)
        m_shelf->renamed(from, to);
    m_shelf->look();
    if (failed)
        markFailed(job.failedSources);
    lookBeside();
    if (const auto then = m_afterPacking.take(job.id); then && !job.created.isEmpty() && !failed) {
        then(job.created.constFirst());
        return;
    }
    if (job.kind == Kind::Pack)
        archiveMade(job);
    switch (job.kind) {
    case Kind::WriteFile:
        if (!job.created.isEmpty()) {
            const QByteArray &file = job.created.constFirst();
            if (active()->folder() == parentOf(file) && !active()->showsFound())
                active()->expectCursor(file);
            const QString key = m_commands.find(u"file.rename"_s)->keyText();
            const QString name = readable(nameOf(file));
            m_notice->show(key.isEmpty()
                               ? tr("Pasted as “%1”.").arg(name)
                               : tr("Pasted as “%1”. %2 gives it another name.").arg(name, key),
                           tr("Undo"), [this] { m_operations.undo(); });
            return;
        }
        [[fallthrough]];
    case Kind::Rename:
    case Kind::MakeFolder:
    case Kind::MakeFile:
        if (failed && first) {
            for (Pane *pane : m_panes)
                pane->expectCursor({});
            showProblem(this,
                        job.kind == Kind::Rename       ? tr("Could not rename")
                        : job.kind == Kind::MakeFolder ? tr("Could not create the folder")
                                                       : tr("Could not create the file"),
                        u"%1: %2"_s.arg(readable(nameOf(first->path)), first->reason));
        }
        return;
    case Kind::Trash: {
        QList<QByteArray> withoutTrash;
        for (const Operations::Failure &failure : job.failures)
            if (failure.kind == Operations::Failure::Kind::NoTrash)
                withoutTrash.append(failure.path);
        if (!withoutTrash.isEmpty() && !Dialog::isAnyOpen()) {
            askToConfirm(this, tr("There is no trash on this disk"),
                         tr("Delete permanently instead? This cannot be undone."),
                         readableNames(withoutTrash), tr("Delete Permanently"),
                         Button::Kind::Danger,
                         [this, withoutTrash] { m_operations.remove(withoutTrash); });
            return;
        }
        break;
    }
    default:
        break;
    }
    if (failed || job.state == State::Cancelled)
        return; // The bar of the jobs says it.
    if (!isActiveWindow())
        QApplication::alert(this);
    if (!m_store.settings.showDone)
        return;
    const bool canUndo = job.kind == Kind::Copy || job.kind == Kind::Move ||
                         job.kind == Kind::Trash || job.kind == Kind::Unpack ||
                         job.kind == Kind::Pack || job.kind == Kind::Mode;
    m_notice->show(describe(job), canUndo && m_operations.undoLabel() ? tr("Undo") : QString(),
                   [this] { m_operations.undo(); });
}

/// What did not work stays selected, so that the same key tries it once more.
void MainWindow::markFailed(const QList<QByteArray> &paths) {
    for (Pane *pane : m_panes) {
        const Listing *listing = pane->list()->listing();
        if (!listing)
            continue;
        QList<uint32_t> ids;
        for (const QByteArray &path : paths) {
            const QByteArray inside = insideOf(pane->folder(), path);
            if (const auto id = inside.isEmpty() ? std::nullopt : listing->find(inside))
                ids.append(*id);
        }
        if (!ids.isEmpty())
            pane->list()->changeMarks([&](Listing &marked) {
                for (const uint32_t id : ids)
                    marked.mark(id, true);
            });
    }
}

/// Before the window closes. True if nothing is going on, or the person wants to quit anyway.
bool MainWindow::mayQuit() {
    for (FilePanel *panel : findChildren<FilePanel *>())
        if (panel->isUnsaved()) {
            panel->leaveEditor([this] { close(); });
            return false;
        }
    m_operations.refresh();
    if (m_quitAnyway)
        return true;
    if (!m_operations.isAnythingRunning())
        return askAboutTerminals();
    int count = 0;
    for (const Operations::Job &job : m_operations.jobs())
        count += !job.isOver() && job.state != Operations::JobState::Interrupted;
    askToConfirm(
        this, tr("Jobs are still running"),
        count == 1
            ? tr("One job is not finished. You can resume it the next time you open the program.")
            : tr("%1 jobs are not finished. You can resume them the next time you open the "
                 "program.")
                  .arg(count),
        {}, tr("Quit Now"), Button::Kind::Danger, [this] {
            m_quitAnyway = true;
            close();
        });
    return false;
}

/// Places as a menu, for when their panel is hidden.
void MainWindow::showPlacesMenu() {
    auto *menu = new Menu(this);
    QString section;
    for (const Places::Entry &entry : m_places->entries()) {
        if (!entry.section.isEmpty() && !section.isEmpty())
            menu->addSeparator();
        if (!entry.section.isEmpty())
            section = entry.section;
        QAction *action = menu->addEntry(entry.title, entry.icon, [this, entry] {
            if (entry.path.isEmpty())
                goToServer(entry.server);
            else
                active()->open(entry.path);
        });
        action->setCheckable(true);
        action->setChecked(!entry.path.isEmpty() && entry.path == active()->folder());
    }
    const IconButton *button = m_toolbar->buttonFor(u"go.placesMenu"_s);
    if (button && button->isVisible())
        menu->openBelow(button);
    else
        menu->openAt(m_toolbar->mapToGlobal(QPoint(px(12), m_toolbar->height())));
}
