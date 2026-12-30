/// What the window does with documents: reading them as texts, and giving them to Obsidian.

#include "main_window.h"

#include "conversion.h"
#include "documents.h"
#include "format.h"
#include "highlighter.h"
#include "notice.h"
#include "obsidian_dialog.h"

#include <QDesktopServices>
#include <QFileInfo>
#include <QThreadPool>
#include <QUrl>

using namespace Qt::StringLiterals;
using Reading = Documents::Reading;

namespace {

/// Whether a file with this name becomes a note when it goes to Obsidian. Pictures stay pictures.
bool isNote(const QByteArray &path) {
    const Reading reading = Documents::readingOf(path);
    const QByteArray name = nameOf(path).toLower();
    return reading == Reading::Document || reading == Reading::Printed || name.endsWith(".txt") ||
           name.endsWith(".text");
}

} // namespace

/// The selected files that are no folders.
QList<QByteArray> MainWindow::chosenFiles() const {
    const Listing *listing = list()->listing();
    if (!listing)
        return {};
    const auto isFile = [listing](uint32_t id) {
        const auto row = listing->entry(id);
        return row && !isFolderLike(*row);
    };
    if (listing->marks().count > 0) {
        const QList<uint32_t> chosen = listing->chosen();
        if (!std::all_of(chosen.cbegin(), chosen.cend(), isFile))
            return {};
    } else if (!list()->cursor() || !isFile(*list()->cursor())) {
        return {};
    }
    return list()->chosenPaths();
}

void MainWindow::addDocumentCommands() {
    const QString file = tr("File");
    const auto readable = [this] {
        // Asked at every step of the cursor, so not about thousands of files.
        const Listing *listing = list()->listing();
        if (!listing || listing->marks().count > 200)
            return false;
        const QList<QByteArray> files = chosenFiles();
        return !files.isEmpty() && std::all_of(files.cbegin(), files.cend(), [](const auto &path) {
            return Documents::readingOf(path) != Reading::Unknown;
        });
    };
    m_commands
        .add(u"file.toMarkdown"_s, file, tr("Convert to Markdown"), Icon::Text, {},
             [this] { convertToMarkdown(chosenFiles()); })
        .possible = readable;
    m_commands
        .add(u"edit.copyContents"_s, tr("Edit"), tr("Copy Text of the File"), Icon::Copy, {},
             [this] { copyTextOf(chosenFiles()); })
        .possible = [this] {
        const Listing *listing = list()->listing();
        return listing && listing->marks().count <= 200 && !chosenFiles().isEmpty();
    };
    m_commands
        .add(u"file.toObsidian"_s, file, tr("Send to Obsidian…"), Icon::Go, {},
             [this] { sendToObsidian(list()->chosenPaths()); })
        .possible = [this] {
        const Listing *listing = list()->listing();
        return m_hasVaults && listing && (list()->cursor() || listing->marks().count > 0) &&
               !list()->isChoicePacked();
    };
    lookForVaults();
}

/// Whether there is Obsidian at all. Otherwise nobody needs to see a command for it.
void MainWindow::lookForVaults() {
    QThreadPool::globalInstance()->start([self = QPointer<MainWindow>(this), application = qApp] {
        const bool any = !Documents::vaults().isEmpty();
        QMetaObject::invokeMethod(
            application,
            [self, any] {
                if (self)
                    self->m_hasVaults = any;
            },
            Qt::QueuedConnection);
    });
}

void MainWindow::convertToMarkdown(const QList<QByteArray> &files) {
    if (files.isEmpty())
        return;
    // In an archive nothing can be written.
    const QByteArray folder =
        active()->archive().isEmpty() ? parentOf(files.constFirst()) : folderForCopies();
    auto *conversion = new Conversion(this, m_store.settings, files, folder);
    connect(conversion, &Conversion::settingsChanged, &m_store, &Store::save);
    connect(conversion, &Conversion::finished, this,
            [this, folder, pane = QPointer<Pane>(active()),
             cursor = active()->list()->cursorPath()](const QList<Conversion::Outcome> &done) {
                if (done.isEmpty())
                    return;
                const QByteArray first = done.constFirst().result.saved;
                // Unless the person has gone on to something else meanwhile.
                if (pane && pane->folder() == folder && pane->list()->cursorPath() == cursor)
                    pane->expectCursor(first);
                tellAboutNotes(
                    done, done.size() == 1
                              ? tr("“%1” is ready").arg(readable(nameOf(first)))
                              : tr("%1 Markdown files are ready").arg(formatCount(done.size())));
            });
}

/// Says that files were written, and offers to take that back.
void MainWindow::tellAboutNotes(const QList<Conversion::Outcome> &done, const QString &text) {
    QList<QByteArray> made;
    for (const Conversion::Outcome &one : done) {
        made << one.result.saved;
        if (!one.result.savedPictures.isEmpty())
            made << one.result.savedPictures;
    }
    m_notice->show(text, tr("Undo"), [this, made] {
        if (!serverRootOf(made.constFirst()).isEmpty())
            askToRemove(made);
        else if (m_operations.trash(made) != 0)
            transferStarted(made);
    });
}

void MainWindow::copyTextOf(const QList<QByteArray> &files) {
    if (files.isEmpty())
        return;
    auto *conversion = new Conversion(this, m_store.settings, files, {});
    connect(conversion, &Conversion::settingsChanged, &m_store, &Store::save);
    connect(conversion, &Conversion::finished, this,
            [this](const QList<Conversion::Outcome> &done) {
                QStringList texts;
                for (const Conversion::Outcome &one : done)
                    texts << one.result.markdown;
                const QString text = texts.join(u'\n');
                if (text.trimmed().isEmpty()) {
                    if (!done.isEmpty())
                        m_notice->show(tr("There is no text in it"));
                    return;
                }
                copyText(text);
                m_notice->show(tr("Copied a text of %1 letters").arg(formatCount(text.size())));
            });
}

void MainWindow::sendToObsidian(const QList<QByteArray> &paths) {
    const QList<QByteArray> vaults = Documents::vaults();
    m_hasVaults = !vaults.isEmpty();
    if (paths.isEmpty() || vaults.isEmpty()) {
        showProblem(this, tr("There is no vault of Obsidian"),
                    tr("Open a folder as a vault in Obsidian first."));
        return;
    }
    QList<QByteArray> notes;
    QList<QByteArray> others;
    const QList<QByteArray> files = chosenFiles();
    for (const QByteArray &path : paths)
        (isNote(path) && (files.contains(path) || !QFileInfo(readable(path)).isDir()) ? notes
                                                                                      : others)
            << path;
    auto *dialog =
        new ObsidianDialog(this, m_store.settings, vaults, static_cast<int>(notes.size()),
                           static_cast<int>(others.size()));
    connect(dialog, &ObsidianDialog::chosen, this,
            [this, notes, others](const QByteArray &folder, bool isOpened) {
                m_store.save();
                if (!others.isEmpty())
                    startQuietly(Operations::Transfer::Copy, others, folder);
                if (notes.isEmpty())
                    return;
                auto *conversion = new Conversion(this, m_store.settings, notes, folder);
                connect(conversion, &Conversion::settingsChanged, &m_store, &Store::save);
                connect(conversion, &Conversion::finished, this,
                        [this, isOpened](const QList<Conversion::Outcome> &done) {
                            if (done.isEmpty())
                                return;
                            const QByteArray first = done.constFirst().result.saved;
                            tellAboutNotes(
                                done,
                                done.size() == 1
                                    ? tr("“%1” is in Obsidian").arg(readable(nameOf(first)))
                                    : tr("%1 notes are in Obsidian").arg(formatCount(done.size())));
                            if (isOpened)
                                QDesktopServices::openUrl(QUrl::fromEncoded(
                                    "obsidian://open?path=" + first.toPercentEncoding()));
                        });
            });
}
