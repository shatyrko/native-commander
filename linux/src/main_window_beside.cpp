/// What the window shows of the file under the cursor beside the list: the inspector at the right
/// edge, and the preview in place of a pane.

#include "main_window.h"

#include "file_info.h"
#include "file_panel.h"
#include "format.h"
#include "permissions_dialog.h"
#include "quick_view.h"
#include "side_card.h"

using namespace Qt::StringLiterals;

namespace {
/// A cursor that moves faster than this only has to be followed when it stops.
constexpr int hurry = 90;
} // namespace

void MainWindow::setUpBeside() {
    m_inspectorCard = new SideCard(this);
    m_inspector = new FileInfo(m_inspectorCard);
    m_inspectorCard->hide();
    connect(m_inspector, &FileInfo::permissionsWanted, this,
            [this](const QByteArray &path) { askForPermissions(this, m_operations, {path}); });
    m_previewCard = new SideCard(this);
    m_preview = new FilePanel(m_previewCard);
    m_previewCard->hide();
    connect(m_preview, &FilePanel::closeWanted, this, [this] { setPreviewShown(false); });
    connect(m_preview->view(), &FileView::editingChanged, this, [this] {
        m_preview->setHint(m_preview->isEditing() ? tr("Ctrl+S  save     Esc  back to reading")
                                                  : QString());
        if (m_preview->isEditing())
            return;
        list()->setFocus();
        // The cursor may have gone to another file in the meantime.
        m_follow.start();
    });
    m_preview->view()->setCountsFarFolders(false);
    connect(m_preview->view(), &FileView::pathWanted, this, &MainWindow::goTo);
    connect(m_preview, &FilePanel::openWanted, this,
            [this] { openPath(QByteArray(m_preview->path())); });

    m_follow.setSingleShot(true);
    m_follow.setInterval(hurry);
    connect(&m_follow, &QTimer::timeout, this, &MainWindow::lookBeside);

    const QString view = tr("View");
    m_commands
        .add(u"view.preview"_s, view, tr("Preview in the Other Pane"), Icon::Preview, u"Ctrl+F9"_s,
             [this] { setPreviewShown(!m_previewShown); })
        .on = [this] { return m_previewShown; };
    m_commands
        .add(u"view.inspector"_s, view, tr("Inspector"), Icon::Info, u"Alt+Return"_s,
             [this] {
                 m_store.settings.inspectorShown = !m_store.settings.inspectorShown;
                 m_store.save();
                 place();
                 lookBeside();
                 m_toolbar->updateStates();
             })
        .on = [this] { return m_store.settings.inspectorShown; };
}

/// Changes the text under the cursor where it is shown, or in Quick View if it is not.
void MainWindow::editHere() {
    if (m_previewCard->isVisible()) {
        lookBeside();
        m_preview->view()->edit();
    } else if (QuickView *view = showQuickView(viewedIn(list()))) {
        view->panel()->view()->edit();
    }
}

void MainWindow::setPreviewShown(bool shown) {
    if (!shown && m_preview->isEditing()) {
        m_preview->leaveEditor([this] { setPreviewShown(false); });
        return;
    }
    m_previewShown = shown;
    if (shown) {
        // It needs a second place beside the list.
        if (paneCount() < 2)
            addPane();
        m_onePane = false;
    }
    place();
    lookBeside();
    m_toolbar->updateStates();
    saveState();
}

/// Goes after the cursor of the active pane, but not to every file that a held key runs past.
void MainWindow::followCursor() {
    if (!m_previewShown && !m_store.settings.inspectorShown)
        return;
    const bool fast = m_cursorMoved.isValid() && m_cursorMoved.elapsed() < hurry;
    m_cursorMoved.start();
    if (fast)
        m_follow.start();
    else
        lookBeside();
}

void MainWindow::lookBeside() {
    m_follow.stop();
    if (!m_started)
        return;
    const QByteArray &folder = list()->folder();
    const QByteArray cursor = list()->cursorPath();
    const QByteArray path = cursor.isEmpty() ? QByteArray() : joined(folder, cursor);

    // What is not saved stays, wherever the cursor goes.
    if (m_previewShown && !m_preview->isUnsaved()) {
        m_preview->setPath(path);
        if (path.isEmpty())
            m_preview->view()->showNothing(tr("The file under the cursor is shown here"));
        else
            m_preview->view()->showFile(path);
    }
    if (!m_store.settings.inspectorShown)
        return;
    // Twice the same picture would say nothing new.
    m_inspector->setContentsShown(!m_previewShown);
    const Listing *listing = list()->listing();
    const NcMarks marks = listing ? listing->marks() : NcMarks{};
    if (marks.count > 1) {
        const auto folders = static_cast<qint64>(marks.folders);
        const auto files = static_cast<qint64>(marks.count) - folders;
        QStringList lines;
        if (folders > 0)
            lines << (folders == 1 ? tr("1 folder") : tr("%1 folders").arg(formatCount(folders)));
        if (files > 0)
            lines << (files == 1 ? tr("1 file") : tr("%1 files").arg(formatCount(files)));
        if (marks.bytes > 0)
            lines << (folders > 0 ? tr("%1 without the folders") : u"%1"_s)
                         .arg(formatSize(marks.bytes));
        m_inspector->showWords(tr("%1 selected").arg(formatCount(folders + files)), lines,
                               Icon::Copy);
    } else {
        m_inspector->showFile(path.isEmpty() ? folder : path);
    }
}
