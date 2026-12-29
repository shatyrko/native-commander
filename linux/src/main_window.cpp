#include "main_window.h"

#include "columns.h"
#include "dialog.h"
#include "file_info.h"
#include "format.h"
#include "job_panel.h"
#include "key_set_dialog.h"
#include "latin_key.h"
#include "layout_menu.h"
#include "menu.h"
#include "notice.h"
#include "palette.h"
#include "permissions_dialog.h"
#include "quick_view.h"
#include "shelf_edge.h"
#include "shelf_panel.h"
#include "side_card.h"
#include "terminal_panel.h"
#include "theme.h"
#include "toolbar_editor.h"

#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QPainter>
#include <QProcess>
#include <QUrl>
#include <QWindow>

using namespace Qt::StringLiterals;

namespace {

constexpr int gap = 6;
constexpr int border = 6;
constexpr int paneLeast = 160;
constexpr int terminalLeast = 96;
constexpr qsizetype recentMost = 8;

QByteArray visitsFile() {
    return QFile::encodeName(Store::folder() + "/visits"_L1);
}

/// The journal of the operations: what was done, for undoing it, and what a crash interrupted.
QByteArray operationsFolder() {
    return QFile::encodeName(Store::folder() + "/operations"_L1);
}

} // namespace

MainWindow::MainWindow(Store &store, QWidget *parent)
    : QWidget(parent), m_store(store), m_operations(operationsFolder()), m_commands(this),
      m_visits(visitsFile()), m_placesCard(new SideCard(this)),
      m_places(new Places(store, m_placesCard)), m_toolbar(nullptr),
      m_panes{new Pane(this), new Pane(this)}, m_jobBar(new JobBar(m_operations, this)),
      m_notice(new Notice(this)) {
    setWindowTitle(u"Native Commander"_s);
    setWindowFlag(Qt::FramelessWindowHint);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setMouseTracking(true);
    setMinimumSize(560, 360);

    addCommands();
    setUpBeside();
    setUpTerminal();
    m_commands.useSet(store.settings.keySet);
    m_commands.setChangedKeys(store.settings.keys);
    m_toolbar = new Toolbar(m_commands, this);
    setUpShelf();
    connect(m_toolbar, &Toolbar::closeWanted, this, &QWidget::close);
    connect(m_toolbar, &Toolbar::titleClicked, this, &MainWindow::showTitleMenu);
    connect(m_toolbar, &Toolbar::menuWanted, this, &MainWindow::showToolbarMenu);
    connect(m_toolbar, &Toolbar::keysReturned, this, [this] { list()->setFocus(); });
    connect(m_toolbar, &Toolbar::keysTaken, this, [this](bool taken) {
        for (Pane *pane : std::as_const(m_panes))
            pane->setKeysElsewhere(taken);
    });
    m_toolbar->filter()->installEventFilter(this);
    connect(m_toolbar->filter(), &QLineEdit::textChanged, this, [this](const QString &text) {
        for (Pane *pane : m_panes)
            pane->list()->setFilter(text);
        updateFilterCount();
    });

    connect(m_places, &Places::folderWanted, this, [this](const QByteArray &folder) {
        setTerminalLarge(false);
        active()->open(folder);
    });
    connect(m_places, &Places::keysReturned, this, [this] { list()->setFocus(); });
    connect(m_places, &Places::menuWanted, this, &MainWindow::showPlaceMenu);
    connect(m_places, &Places::ejectWanted, this, &MainWindow::eject);

    for (Pane *pane : std::as_const(m_panes))
        connectPane(pane);
    connectOperations();
    connect(&Theme::the(), &Theme::changed, this, [this] {
        place();
        update();
    });
    applySettings();
    resize(1280, 800);
}

void MainWindow::connectPane(Pane *pane) {
    // Panes change their numbers, so nothing here may remember one.
    const auto activate = [this, pane] { this->activate(static_cast<int>(m_panes.indexOf(pane))); };
    connect(pane, &Pane::activationWanted, this, activate);
    connect(pane, &Pane::moved, this, [this, pane](const QByteArray &from, const QByteArray &to) {
        if (m_inStep && pane == active())
            walkInStep(pane, from, to);
    });
    connect(pane, &Pane::fileActivated, this, &MainWindow::openFile);
    connect(pane, &Pane::folderChanged, this, &MainWindow::updateFolder);
    connect(pane, &Pane::opened, this, [this, pane](const QString &error) {
        if (error.isEmpty() && !pane->showsFound())
            rememberFolder(pane->folder());
        updateExpected();
        updateFilterCount();
        m_toolbar->updateStates();
    });
    connect(pane, &Pane::stateChanged, this, &MainWindow::saveState);
    connect(pane, &Pane::entryMenuWanted, this, &MainWindow::showEntryMenu);
    connect(pane, &Pane::columnMenuWanted, this, [this, activate](const QPoint &at) {
        activate();
        showColumnMenu(at);
    });
    connect(pane, &Pane::pathMenuWanted, this,
            [this, activate](const QByteArray &path, const QPoint &at) {
                activate();
                showPathMenu(path, at);
            });
    connect(pane, &Pane::tabMenuWanted, this, [this, activate](int tab, const QPoint &at) {
        activate();
        showTabMenu(tab, at);
    });
    connect(pane, &Pane::marksMenuWanted, this, &MainWindow::showMarksMenu);
    connect(pane->list(), &FileList::marksChanged, this, &MainWindow::updateFilterCount);
    const auto follow = [this, pane] {
        if (pane == active())
            followCursor();
    };
    connect(pane->list(), &FileList::cursorChanged, this, follow);
    connect(pane->list(), &FileList::marksChanged, this, follow);
    connect(pane->list(), &FileList::escaped, this, [this, pane] {
        if (filter()->text().isEmpty())
            pane->closeSearch();
        else
            filter()->clear();
    });
    connect(pane->list(), &FileList::dropped, this, &MainWindow::filesDropped);
    connect(
        pane->list(), &FileList::renameWanted, this,
        [this, pane](const QByteArray &path, const QString &name) { rename(pane, path, name); });
    connect(pane->columns()->info(), &FileInfo::permissionsWanted, this,
            [this](const QByteArray &path) { askForPermissions(this, m_operations, {path}); });
}

void MainWindow::start(const QByteArray &left, const QByteArray &right) {
    for (const QJsonValue &value : m_store.state.value("recent"_L1).toArray())
        m_recent.append(QByteArray::fromPercentEncoding(value.toString().toLatin1()));
    m_places->setRecent(m_recent);
    m_onePane = m_store.state.value("onePane"_L1).toBool();
    m_placesWidth = qBound(160, m_store.state.value("placesWidth"_L1).toInt(250), 480);
    m_inspectorWidth = qBound(200, m_store.state.value("inspectorWidth"_L1).toInt(290), 640);
    m_shelfWidth = qBound(200, m_store.state.value("shelfWidth"_L1).toInt(270), 640);
    const QJsonArray size = m_store.state.value("size"_L1).toArray();
    if (size.size() == 2)
        resize(qBound(560, size.at(0).toInt(), 7680), qBound(360, size.at(1).toInt(), 4320));

    // The panes stand as before, also if they shall start in the home folder.
    const QJsonObject before = m_store.state.value("view"_L1).toObject();
    m_arrangement = Arrangement::fromJson(before.value("arrangement"_L1).toObject());
    if (!right.isEmpty() && m_arrangement.count() < 2)
        m_arrangement = Arrangement();
    setPaneCount(m_arrangement.count());
    m_inStep = before.value("inStep"_L1).toBool();
    const QJsonArray panes = before.value("panes"_L1).toArray();
    const auto begin = [&](int index, const QByteArray &wanted) {
        QJsonObject pane = panes.at(index).toObject();
        if (!wanted.isEmpty() || !m_store.settings.restoreTabs)
            pane.remove("tabs"_L1);
        this->pane(index)->restore(pane, wanted.isEmpty() ? homeFolder() : wanted);
    };
    for (int index = 0; index < paneCount(); ++index)
        begin(index, index == 0 ? left : index == 1 ? right : QByteArray());
    const int last = paneCount() - 1;
    m_previewShown = last > 0 && m_store.state.value("preview"_L1).toBool();
    m_destination = qBound(0, before.value("destination"_L1).toInt(1), last);
    activate(left.isEmpty() ? qBound(0, before.value("active"_L1).toInt(), last) : 0);
    m_terminalHeight =
        qBound(terminalLeast, m_store.state.value("terminalHeight"_L1).toInt(260), 2000);
    if (m_store.state.value("terminal"_L1).toBool())
        setTerminalShown(true);
    place();
    m_started = true;
    lookBeside();
}

// ---- Commands ----

void MainWindow::addCommands() {
    addFileCommands();
    addOperationCommands();
    addNavigationCommands();
    addMarkCommands();
    addViewCommands();
    addTerminalCommands();
    addDiskCommands();
    addShelfCommands();
}

void MainWindow::addNavigationCommands() {
    const QString go = tr("Go");
    m_commands
        .add(u"go.open"_s, go, tr("Open"), Icon::FolderOpen, {},
             [this] {
                 if (const auto id = list()->cursor())
                     emit list() -> activated(*id);
             })
        .fixedKey = tr("Enter");
    m_commands
        .add(u"go.back"_s, go, tr("Back"), Icon::ArrowLeft, u"Alt+Left Ctrl+["_s,
             [this] { active()->goBack(); })
        .possible = [this] { return active()->canGoBack(); };
    m_commands
        .add(u"go.forward"_s, go, tr("Forward"), Icon::ArrowRight, u"Alt+Right Ctrl+]"_s,
             [this] { active()->goForward(); })
        .possible = [this] { return active()->canGoForward(); };
    m_commands
        .add(u"go.up"_s, go, tr("Parent Folder"), Icon::ArrowUp, u"Backspace Ctrl+PgUp Alt+Up"_s,
             [this] { active()->goUp(); })
        .possible = [this] { return active()->folder().size() > 1; };
    m_commands.add(u"go.inside"_s, go, tr("Open as Folder"), Icon::FolderOpen, u"Ctrl+PgDown"_s,
                   [this] {
                       // Never starts a file. Many of them are archives, also documents and
                       // programs.
                       const auto id = list()->cursor();
                       const auto row = id ? list()->listing()->entry(*id) : std::nullopt;
                       if (row && (isFolderLike(*row) || active()->archive().isEmpty()))
                           active()->open(joined(active()->folder(), list()->listing()->path(*id)));
                   });
    m_commands.add(u"go.root"_s, go, tr("File System Root"), Icon::Disk, u"Ctrl+\\"_s,
                   [this] { active()->open("/"); });
    m_commands.add(u"go.home"_s, go, tr("Home"), Icon::Home, u"Alt+Home"_s,
                   [this] { active()->open(homeFolder()); });
    m_commands.add(u"go.folder"_s, go, tr("Go to Folder…"), Icon::Go, u"Ctrl+P Ctrl+G"_s,
                   [this] { showGoTo(); });
    m_commands.add(u"go.path"_s, go, tr("Edit Path"), Icon::Pencil, u"Ctrl+L Alt+D"_s,
                   [this] { active()->editPath(); });
    m_commands.add(u"go.search"_s, go, tr("Search Files…"), Icon::Search, u"Ctrl+Shift+S Alt+F7"_s,
                   [this] {
                       // Whoever has filtered this folder now looks for the same thing below it.
                       const QString wanted = filter()->text();
                       filter()->clear();
                       active()->startSearch(false, wanted);
                   });
    m_commands.add(u"go.searchText"_s, go, tr("Search Text in Files…"), Icon::Text,
                   u"Ctrl+Shift+F"_s, [this] { active()->startSearch(true); });
    for (const QString &id : {u"go.search"_s, u"go.searchText"_s}) {
        Command *search = m_commands.find(id);
        search->possible = [this] { return active()->archive().isEmpty(); };
        search->reason = [this] {
            return active()->archive().isEmpty() ? QString()
                                                 : tr("Search does not look inside archives yet");
        };
    }
    m_commands
        .add(u"go.reveal"_s, go, tr("Show in Its Folder"), Icon::Go, u"Ctrl+Shift+O"_s,
             [this] { active()->reveal(joined(active()->folder(), list()->cursorPath())); })
        .possible = [this] { return active()->showsFound() && list()->cursor(); };
    m_commands.add(u"go.refresh"_s, go, tr("Refresh"), Icon::Refresh, u"Ctrl+R"_s,
                   [this] { active()->reread(); });
    m_commands.add(u"go.inOther"_s, go, tr("Open in Other Pane"), Icon::TwoPanes,
                   u"Ctrl+Right Ctrl+Left"_s, [this] {
                       const auto id = list()->cursor();
                       const auto row = id ? list()->listing()->entry(*id) : std::nullopt;
                       other()->open(row && isFolderLike(*row)
                                         ? joined(active()->folder(), list()->listing()->path(*id))
                                         : active()->folder());
                   });
    m_commands.add(u"go.places"_s, go, tr("Focus Places"), Icon::Places, u"Ctrl+Shift+B"_s, [this] {
        if (m_placesCard->isHidden())
            m_commands.run(u"view.places"_s);
        m_places->takeKeys();
    });

    m_commands
        .add(u"go.placesMenu"_s, go, tr("Places Menu"), Icon::Star, u"Ctrl+Shift+L"_s,
             [this] { showPlacesMenu(); })
        .possible = [this] { return !m_store.settings.placesShown; };

    const QString tabs = tr("Tabs");
    m_commands.add(u"tab.new"_s, tabs, tr("New Tab"), Icon::Plus, u"Ctrl+T"_s,
                   [this] { active()->newTab(active()->folder()); });
    m_commands.add(
        u"tab.newFromFolder"_s, tabs, tr("Open in a New Tab"), Icon::Plus, u"Ctrl+Up"_s, [this] {
            const auto id = list()->cursor();
            const auto row = id ? list()->listing()->entry(*id) : std::nullopt;
            if (row && isFolderLike(*row))
                active()->newTab(joined(active()->folder(), list()->listing()->path(*id)));
            else
                active()->newTab(active()->folder());
        });
    m_commands
        .add(u"tab.close"_s, tabs, tr("Close Tab"), Icon::X, u"Ctrl+W"_s,
             [this] { active()->closeTab(); })
        .possible = [this] { return active()->tabCount() > 1; };
    m_commands
        .add(u"tab.reopen"_s, tabs, tr("Reopen Closed Tab"), Icon::Undo, u"Ctrl+Shift+T"_s,
             [this] { active()->reopenTab(); })
        .possible = [this] { return active()->canReopenTab(); };
    m_commands.add(u"tab.next"_s, tabs, tr("Next Tab"), Icon::ArrowRight, u"Ctrl+Tab"_s,
                   [this] { active()->nextTab(1); });
    m_commands.add(u"tab.previous"_s, tabs, tr("Previous Tab"), Icon::ArrowLeft,
                   u"Ctrl+Shift+Tab"_s, [this] { active()->nextTab(-1); });
}

void MainWindow::addFileCommands() {
    const QString file = tr("File");
    const auto onFile = [this] {
        const auto row =
            list()->cursor() ? list()->listing()->entry(*list()->cursor()) : std::nullopt;
        return row && !isFolderLike(*row);
    };
    m_commands
        .add(u"file.view"_s, file, tr("Quick View"), Icon::Eye, u"Space F3"_s,
             [this] { showQuickView(viewedIn(list())); })
        .possible = [this] { return list()->cursor().has_value(); };
    m_commands
        .add(u"file.sizes"_s, file, tr("Calculate Folder Sizes"), Icon::Disk, u"Ctrl+Alt+S"_s,
             [this] { active()->countSizes(); })
        .possible = [this] { return active()->canCountSizes(); };
    m_commands
        .add(u"file.edit"_s, file, tr("Open in Editor"), Icon::Pencil, u"F4"_s,
             [this] { editFile(joined(active()->folder(), list()->cursorPath())); })
        .possible = onFile;
}

void MainWindow::addMarkCommands() {
    const QString group = tr("Select");
    const auto all = [this](NcMarkAll how) {
        list()->changeMarks([how](Listing &listing) { listing.markAll(how); });
    };
    const auto extension = [this](bool mark) {
        if (const auto id = list()->cursor())
            list()->changeMarks([&](Listing &listing) { listing.markSameExtension(*id, mark); });
    };
    m_commands.add(u"mark.toggle"_s, group, tr("Select and Move Down"), Icon::CheckCircle, u"Ins"_s,
                   [this] { list()->markCursorAndGoOn(); });
    m_commands.add(u"mark.all"_s, group, tr("Select All"), Icon::Check, u"Ctrl+A"_s,
                   [all] { all(NC_MARK_ALL); });
    m_commands.add(u"mark.none"_s, group, tr("Deselect All"), Icon::X, u"Num+/"_s,
                   [all] { all(NC_UNMARK_ALL); });
    m_commands.add(u"mark.opposite"_s, group, tr("Invert Selection"), Icon::Swap, u"Num+*"_s,
                   [all] { all(NC_MARK_OPPOSITE); });
    m_commands.add(u"mark.again"_s, group, tr("Restore Last Selection"), Icon::Undo,
                   u"Ctrl+Shift+A"_s, [all] { all(NC_MARK_AGAIN); });
    m_commands.add(u"mark.pattern"_s, group, tr("Select by Pattern…"), Icon::Plus,
                   u"Num++ Ctrl+="_s, [this] { askForPattern(true); });
    m_commands.add(u"mark.unpattern"_s, group, tr("Deselect by Pattern…"), Icon::Minus, u"Num+-"_s,
                   [this] { askForPattern(false); });
    m_commands.add(u"mark.extension"_s, group, tr("Select Same Extension"), Icon::Document,
                   u"Alt+Num++"_s, [extension] { extension(true); });
    m_commands.add(u"mark.unextension"_s, group, tr("Deselect Same Extension"), Icon::Document,
                   u"Alt+Num+-"_s, [extension] { extension(false); });
    m_commands.add(u"mark.differences"_s, group, tr("Select Differences Between Panes"),
                   Icon::TwoPanes, u"Shift+F2"_s, [this] {
                       Listing *one = active()->list()->listing();
                       Listing *two = other()->list()->listing();
                       if (!one || !two || active()->folder() == other()->folder())
                           return;
                       Listing::markDifferences(*one, *two);
                       // Tells both lists that their marks have changed.
                       for (Pane *pane : m_panes)
                           pane->list()->changeMarks([](Listing &) {});
                   });

    const QString edit = tr("Edit");
    m_commands.add(u"edit.copyName"_s, edit, tr("Copy Name"), Icon::Text, u"Ctrl+Return"_s, [this] {
        QStringList names;
        for (const QByteArray &path : list()->chosenPaths())
            names << readable(nameOf(path));
        copyText(names.join(u'\n'));
    });
    m_commands.add(u"edit.copyPath"_s, edit, tr("Copy Path"), Icon::Link, u"Ctrl+Shift+Return"_s,
                   [this] {
                       QStringList paths;
                       for (const QByteArray &path : list()->chosenPaths())
                           paths << readable(path);
                       copyText(paths.isEmpty() ? readable(active()->folder()) : paths.join(u'\n'));
                   });
    m_commands.add(u"edit.copyFolderPath"_s, edit, tr("Copy Folder Path"), Icon::Folder, {},
                   [this] { copyText(readable(active()->folder())); });
}

void MainWindow::addViewCommands() {
    const QString view = tr("View");
    m_commands
        .add(u"view.places"_s, view, tr("Show Places"), Icon::Places, u"Ctrl+B"_s,
             [this] {
                 m_store.settings.placesShown = !m_store.settings.placesShown;
                 m_store.save();
                 place();
                 m_toolbar->updateStates();
             })
        .on = [this] { return m_store.settings.placesShown; };
    m_commands
        .add(u"view.hidden"_s, view, tr("Show Hidden Files"), Icon::Eye, u"Ctrl+. Ctrl+H"_s,
             [this] {
                 m_store.settings.hiddenShown = !m_store.settings.hiddenShown;
                 m_store.save();
                 applySettings();
             })
        .on = [this] { return m_store.settings.hiddenShown; };
    m_commands.add(u"view.toolbar"_s, view, tr("Customize Toolbar…"), Icon::Sliders, {},
                   [this] { showSettings(SettingsWindow::Page::Toolbar); });
    m_commands.add(u"view.toolbarKeys"_s, view, tr("Move the Keys to the Toolbar"), Icon::Go,
                   u"Ctrl+F10"_s, [this] { m_toolbar->takeKeys(); });
    m_commands.add(u"view.filter"_s, view, tr("Filter by Name"), Icon::Search, u"Ctrl+F Ctrl+S"_s,
                   [this] { m_toolbar->openFilter(); });
    const auto sort = [this](Column column) {
        FileList *files = list();
        const bool again = files->sortColumn() == column;
        const bool descending = again && files->sortOrder() == Qt::AscendingOrder;
        files->sortBy(column, descending ? Qt::DescendingOrder : Qt::AscendingOrder);
    };
    const auto addSort = [&](const QString &id, const QString &title, Column column,
                             const QString &keys) {
        m_commands.add(id, view, title, Icon::None, keys, [sort, column] { sort(column); }).on =
            [this, column] { return list()->sortColumn() == column; };
    };
    const auto addView = [&](const QString &id, const QString &title, Icon icon,
                             const QString &keys, FileList::View wanted) {
        m_commands
            .add(id, view, title, icon, keys,
                 [this, wanted] {
                     active()->setView(wanted);
                     m_toolbar->updateStates();
                 })
            .on = [this, wanted] { return active()->view() == wanted; };
    };
    addView(u"view.grid"_s, tr("Grid"), Icon::Grid, u"Ctrl+F1"_s, FileList::View::Grid);
    addView(u"view.list"_s, tr("List"), Icon::List, u"Ctrl+F2"_s, FileList::View::List);
    addView(u"view.columns"_s, tr("Columns"), Icon::Columns, u"Ctrl+F8"_s, FileList::View::Columns);
    m_commands
        .add(u"view.flat"_s, view, tr("Flat View: Files of All Folders"), Icon::Sheet,
             u"Ctrl+Alt+F"_s, [this] { active()->toggleFlat(); })
        .on = [this] { return active()->isFlat(); };
    m_commands.find(u"view.flat"_s)->possible = [this] { return active()->archive().isEmpty(); };
    const auto addPictureSize = [&](const QString &id, const QString &title, Icon icon,
                                    const QString &keys, int step) {
        m_commands
            .add(id, view, title, icon, keys,
                 [this, step] {
                     list()->setTileSide(step == 0 ? usualTile : list()->tileSide() + step);
                 })
            .possible = [this] { return active()->view() == FileList::View::Grid; };
    };
    addPictureSize(u"view.largerPictures"_s, tr("Larger Pictures"), Icon::Plus, u"Ctrl+Alt+="_s,
                   24);
    addPictureSize(u"view.smallerPictures"_s, tr("Smaller Pictures"), Icon::Minus, u"Ctrl+Alt+-"_s,
                   -24);
    addPictureSize(u"view.usualPictures"_s, tr("Usual Size of Pictures"), Icon::Grid,
                   u"Ctrl+Alt+0"_s, 0);
    addSort(u"sort.name"_s, tr("Sort by Name"), Column::Name, u"Ctrl+F3"_s);
    addSort(u"sort.kind"_s, tr("Sort by Extension"), Column::Kind, u"Ctrl+F4"_s);
    addSort(u"sort.modified"_s, tr("Sort by Date"), Column::Modified, u"Ctrl+F5"_s);
    addSort(u"sort.size"_s, tr("Sort by Size"), Column::Size, u"Ctrl+F6"_s);

    const QString panes = tr("Panes");
    const auto several = [this] { return paneCount() > 1; };
    m_commands
        .add(u"pane.next"_s, panes, tr("Next Pane"), Icon::Swap, u"Tab"_s,
             [this] { activate((m_active + 1) % paneCount()); })
        .possible = several;
    m_commands
        .add(u"pane.previous"_s, panes, tr("Previous Pane"), Icon::Swap, u"Shift+Tab"_s,
             [this] { activate((m_active + paneCount() - 1) % paneCount()); })
        .possible = several;
    for (int index = 0; index < Arrangement::most; ++index) {
        const int number = index + 1;
        const QString keys =
            u"Alt+%1"_s.arg(number) + (index < 2 ? u" Alt+F%1"_s.arg(number) : QString());
        m_commands
            .add(u"pane.%1"_s.arg(number), panes, tr("Pane %1").arg(number), Icon::OnePane, keys,
                 [this, index] { activate(index); })
            .possible = [this, index] { return index < paneCount(); };
    }
    m_commands
        .add(u"pane.swap"_s, panes, tr("Swap Panes"), Icon::Swap, u"Ctrl+U"_s,
             [this] {
                 m_panes.swapItemsAt(m_active, m_destination);
                 std::swap(m_active, m_destination);
                 place();
                 saveState();
             })
        .possible = several;
    m_commands
        .add(u"pane.destination"_s, panes, tr("Next Destination"), Icon::Download,
             u"Ctrl+Shift+R"_s,
             [this] {
                 int next = (m_destination + 1) % paneCount();
                 setDestination(next == m_active ? (next + 1) % paneCount() : next);
             })
        .possible = [this] { return paneCount() > 2; };
    m_commands
        .add(u"pane.inStep"_s, panes, tr("Walk in Step"), Icon::Link, u"Ctrl+Shift+W"_s,
             [this] {
                 m_inStep = !m_inStep;
                 saveState();
             })
        .on = [this] { return m_inStep; };
    m_commands
        .add(u"view.onePane"_s, panes, tr("One Pane"), Icon::OnePane, u"Ctrl+Shift+1"_s,
             [this] { setOnePane(!m_onePane); })
        .on = [this] { return m_onePane; };
    m_commands
        .add(u"pane.equal"_s, panes, tr("Equal Sizes"), Icon::TwoPanes, {},
             [this] {
                 m_arrangement.evenAll();
                 place();
                 saveState();
             })
        .possible = several;
    m_commands
        .add(u"pane.add"_s, panes, tr("Add a Pane"), Icon::Plus, u"Ctrl+Shift+N"_s,
             [this] { addPane(); })
        .possible = [this] { return paneCount() < Arrangement::most; };
    m_commands
        .add(u"pane.remove"_s, panes, tr("Remove the Pane"), Icon::Minus, u"Ctrl+Shift+X"_s,
             [this] { removePane(m_active); })
        .possible = several;
    m_commands
        .add(u"pane.turn"_s, panes, tr("Turn the Layout"), Icon::Refresh, u"Ctrl+Shift+H"_s,
             [this] {
                 m_arrangement.turn();
                 place();
                 saveState();
             })
        .possible = several;

    const QString layouts = tr("Layouts");
    m_commands.add(u"view.layouts"_s, layouts, tr("Layouts and Workspaces…"), Icon::Layout,
                   u"Ctrl+Shift+0"_s, [this] { showLayouts(); });
    const auto addLayout = [&](const QString &id, const QString &title, const QString &key,
                               const Arrangement &arrangement) {
        m_commands
            .add(id, layouts, title, Icon::Layout, key,
                 [this, arrangement] { startView(arrangement); })
            .on = [this, arrangement] { return m_arrangement.looksLike(arrangement); };
    };
    addLayout(u"layout.two"_s, tr("Two Panes"), u"Ctrl+Shift+2"_s, Arrangement::beside(2));
    addLayout(u"layout.three"_s, tr("Three Panes"), u"Ctrl+Shift+3"_s, Arrangement::beside(3));
    addLayout(u"layout.four"_s, tr("Four Panes"), u"Ctrl+Shift+4"_s, Arrangement::ready(4).at(1));
    addLayout(u"layout.twoStacked"_s, tr("Two Panes, Stacked"), u"Ctrl+Shift+5"_s,
              Arrangement::stacked(2));
    addLayout(u"layout.threeStacked"_s, tr("Three Panes, Stacked"), u"Ctrl+Shift+6"_s,
              Arrangement::stacked(3));
    m_commands
        .add(u"layout.back"_s, layouts, tr("Back to the View Before"), Icon::Undo,
             u"Ctrl+Shift+Backspace"_s, [this] { showView(QJsonObject(m_viewBefore)); })
        .possible = [this] { return !m_viewBefore.isEmpty(); };

    m_commands.add(u"view.larger"_s, view, tr("Zoom In"), Icon::Plus, u"Ctrl++"_s,
                   [this] { setZoom(Theme::the().zoom() + 10); });
    m_commands.add(u"view.smaller"_s, view, tr("Zoom Out"), Icon::Minus, u"Ctrl+-"_s,
                   [this] { setZoom(Theme::the().zoom() - 10); });
    m_commands.add(u"view.usualSize"_s, view, tr("Actual Size"), Icon::Search, u"Ctrl+0"_s,
                   [this] { setZoom(100); });
    m_commands
        .add(u"view.fullScreen"_s, view, tr("Full Screen"), Icon::Desktop, u"F11"_s,
             [this] { isFullScreen() ? showNormal() : showFullScreen(); })
        .on = [this] { return isFullScreen(); };

    const QString app = tr("Application");
    m_commands.add(u"app.palette"_s, app, tr("All Commands…"), Icon::Command, u"Ctrl+Shift+P"_s,
                   [this] { showPalette(); });
    m_commands.add(u"app.settings"_s, app, tr("Settings…"), Icon::Sliders, u"Ctrl+,"_s,
                   [this] { showSettings(SettingsWindow::Page::Looks); });
    m_commands.add(u"app.keys"_s, app, tr("Keyboard Shortcuts…"), Icon::Command, u"F1"_s,
                   [this] { showSettings(SettingsWindow::Page::Keys); });
    m_commands.add(u"app.keySet"_s, app, tr("Choose a Set of Keys…"), Icon::Command, {},
                   [this] { askForKeys(); });
    m_commands.add(u"app.menu"_s, app, tr("Menu"), Icon::Menu, u"F10"_s, [this] { showAppMenu(); });
    m_commands.add(u"app.quit"_s, app, tr("Quit"), Icon::X, u"Ctrl+Q"_s, [this] { close(); });
}

// ---- State ----

void MainWindow::activate(int index) {
    index = qBound(0, index, paneCount() - 1);
    setTerminalLarge(false);
    if (index != m_active)
        m_destination = m_active;
    m_active = index;
    for (Pane *pane : std::as_const(m_panes))
        pane->setActive(pane == active());
    updateDestination();
    if (m_onePane || m_previewShown)
        place();
    followCursor();
    // A field of the pane that has the keys already keeps them.
    const QWidget *keys = focusWidget();
    if (!Dialog::isAnyOpen() && !(keys && active()->isAncestorOf(keys)))
        list()->setFocus();
    updateFolder();
    updateFilterCount();
}

void MainWindow::setDestination(int index) {
    m_destination = index;
    updateDestination();
    place();
}

/// Makes sure that the destination is another pane, and shows it if there is more than one other.
void MainWindow::updateDestination() {
    m_destination = qBound(0, m_destination, paneCount() - 1);
    if (m_destination == m_active)
        m_destination = (m_active + 1) % paneCount();
    for (Pane *pane : std::as_const(m_panes))
        pane->setDestination(paneCount() > 2 && pane == other());
}

void MainWindow::setOnePane(bool one) {
    m_onePane = one;
    place();
    m_toolbar->updateStates();
    saveState();
}

// ---- Panes and workspaces ----

void MainWindow::setPaneCount(int count) {
    while (paneCount() < count) {
        auto *pane = new Pane(this);
        m_panes.append(pane);
        connectPane(pane);
        pane->list()->setFilter(filter()->text());
    }
    while (paneCount() > count) {
        Pane *pane = m_panes.takeLast();
        pane->hide();
        pane->deleteLater();
    }
    applySettings();
}

void MainWindow::addPane() {
    if (paneCount() >= Arrangement::most)
        return;
    const QByteArray folder = active()->folder();
    m_arrangement.addPane();
    m_onePane = false;
    setPaneCount(paneCount() + 1);
    m_panes.last()->restore({}, folder);
    activate(paneCount() - 1);
    saveState();
}

void MainWindow::removePane(int index) {
    if (paneCount() <= 1)
        return;
    m_arrangement.removePane(index);
    m_panes.move(index, paneCount() - 1);
    const int before = m_active;
    m_active = qMin(index, paneCount() - 2);
    if (m_destination == index)
        m_destination = 0;
    else if (m_destination > index)
        --m_destination;
    const int next = before == index ? m_active : before - (before > index ? 1 : 0);
    // The keys must not stay in a pane that is about to go.
    m_active = next;
    list()->setFocus();
    setPaneCount(paneCount() - 1);
    activate(next);
    saveState();
}

QJsonObject MainWindow::view(bool allTabs) const {
    QJsonArray panes;
    for (const Pane *pane : m_panes)
        panes.append(pane->state(allTabs));
    return {{u"arrangement"_s, m_arrangement.toJson()},
            {u"panes"_s, panes},
            {u"active"_s, m_active},
            {u"destination"_s, m_destination},
            {u"inStep"_s, m_inStep}};
}

void MainWindow::showView(const QJsonObject &wanted) {
    m_viewBefore = view();
    m_onePane = false;
    m_arrangement = Arrangement::fromJson(wanted.value("arrangement"_L1).toObject());
    m_active = 0;
    list()->setFocus();
    setPaneCount(m_arrangement.count());
    m_inStep = wanted.value("inStep"_L1).toBool();
    const QJsonArray panes = wanted.value("panes"_L1).toArray();
    for (int index = 0; index < paneCount(); ++index)
        pane(index)->restore(panes.at(index).toObject(), homeFolder());
    activate(wanted.value("active"_L1).toInt());
    m_destination = wanted.value("destination"_L1).toInt(1);
    updateDestination();
    m_toolbar->updateStates();
    saveState();
}

void MainWindow::startView(const Arrangement &arrangement) {
    showView({{u"arrangement"_s, arrangement.toJson()}});
}

/// The other panes go the same way, as far as they have such folders.
void MainWindow::walkInStep(const Pane *leader, const QByteArray &from, const QByteArray &to) {
    const auto below = [](const QByteArray &folder, const QByteArray &path) {
        const QByteArray start = joined(folder, "x").chopped(1);
        return path.startsWith(start) ? path.sliced(start.size()) : QByteArray();
    };
    const QByteArray down = below(from, to);
    const QByteArray up = below(to, from);
    if (down.isEmpty() && up.isEmpty())
        return;
    for (Pane *pane : std::as_const(m_panes)) {
        if (pane == leader || pane->isSearching())
            continue;
        QByteArray folder = pane->folder();
        for (qsizetype i = 0; !up.isEmpty() && i <= up.count('/'); ++i)
            folder = parentOf(folder);
        if (!down.isEmpty())
            folder = joined(folder, down);
        const bool packed = Archives::contains(pane->archive(), folder);
        if (folder != pane->folder() && (packed || QFileInfo(readable(folder)).isDir()))
            pane->open(folder);
    }
}

void MainWindow::showLayouts() {
    auto *menu =
        new LayoutMenu(this, m_arrangement, m_store.settings.workspaces, !m_viewBefore.isEmpty());
    const auto command = [this](const QString &id) { return [this, id] { m_commands.run(id); }; };
    connect(menu, &LayoutMenu::chosen, this, &MainWindow::startView);
    connect(menu, &LayoutMenu::addWanted, this, command(u"pane.add"_s));
    connect(menu, &LayoutMenu::removeWanted, this, command(u"pane.remove"_s));
    connect(menu, &LayoutMenu::turnWanted, this, command(u"pane.turn"_s));
    connect(menu, &LayoutMenu::evenWanted, this, command(u"pane.equal"_s));
    connect(menu, &LayoutMenu::backWanted, this, command(u"layout.back"_s));
    connect(menu, &LayoutMenu::saveWanted, this, [this] { askForWorkspaceName(-1); });
    connect(menu, &LayoutMenu::renameWanted, this, &MainWindow::askForWorkspaceName);
    QList<Workspace> &workspaces = m_store.settings.workspaces;
    connect(menu, &LayoutMenu::workspaceWanted, this,
            [this, &workspaces](int index) { showView(QJsonObject(workspaces.at(index).view)); });
    connect(menu, &LayoutMenu::updateWanted, this, [this, &workspaces](int index) {
        workspaces[index].view = view(false);
        m_store.save();
        m_notice->show(tr("Updated “%1”").arg(workspaces.at(index).name), {}, {});
    });
    connect(menu, &LayoutMenu::deleteWanted, this, [this, &workspaces](int index) {
        const Workspace gone = workspaces.takeAt(index);
        m_store.save();
        m_notice->show(tr("Deleted “%1”").arg(gone.name), tr("Undo"), [this, gone, index] {
            m_store.settings.workspaces.insert(index, gone);
            m_store.save();
        });
    });
    const QWidget *button = m_toolbar->buttonFor(u"view.layouts"_s);
    menu->openBelow(button ? button : m_toolbar);
}

/// For a new workspace (-1) with what is shown now, or a new name for an old one.
void MainWindow::askForWorkspaceName(int index) {
    const QList<Workspace> &workspaces = m_store.settings.workspaces;
    const bool isNew = index < 0;
    const auto check = [this, index](const QString &text) {
        const QList<Workspace> &all = m_store.settings.workspaces;
        for (qsizetype i = 0; i < all.size(); ++i)
            if (i != index && all.at(i).name == text.trimmed())
                return tr("This name is already taken");
        return text.trimmed().isEmpty() ? tr("Type a name") : QString();
    };
    askForText(
        this, isNew ? tr("Save This View") : tr("Rename Workspace"), tr("Name"),
        isNew ? readable(nameOf(active()->folder())) : workspaces.at(index).name,
        isNew ? tr("Save") : tr("Rename"), check,
        [this, index](const QString &text) {
            QList<Workspace> &all = m_store.settings.workspaces;
            if (index < 0)
                all.append({text.trimmed(), view(false)});
            else if (index < all.size())
                all[index].name = text.trimmed();
            m_store.save();
        },
        isNew ? tr("It keeps how the panes stand and the folder of each pane.") : QString());
}

void MainWindow::setZoom(int percent) {
    m_store.settings.zoom = qBound(50, percent, 300);
    m_store.save();
    Theme::the().setZoom(m_store.settings.zoom);
}

void MainWindow::applySettings() {
    for (Pane *pane : m_panes) {
        pane->list()->setHiddenShown(m_store.settings.hiddenShown);
        pane->list()->setStriped(m_store.settings.striped);
        pane->list()->setPictures(m_store.settings.pictures);
        pane->looksChanged();
        pane->setTabStripAlways(m_store.settings.tabStripAlways);
        pane->setArchivesOpened(m_store.settings.archivesOpened);
        pane->setSizesCounted(m_store.settings.sizesCounted);
        pane->setReadmeShown(m_store.settings.readmeShown);
    }
    m_places->rebuild();
    m_terminal->applySettings();
    place();
    if (m_toolbar)
        m_toolbar->setItems(m_store.settings.toolbar);
}

void MainWindow::updateFolder() {
    const QByteArray &folder = active()->folder();
    const QString title = folder == homeFolder() ? tr("Home")
                          : folder.size() <= 1   ? tr("File System")
                                                 : readable(nameOf(folder));
    m_toolbar->setTitle(title);
    setWindowTitle(title + u" – Native Commander"_s);
    m_places->setCurrent(folder);
    m_toolbar->updateStates();
}

void MainWindow::updateFilterCount() {
    const Listing *listing = list()->listing();
    m_toolbar->setFilterCount(filter()->text().isEmpty() || !listing
                                  ? QString()
                                  : formatCount(static_cast<qint64>(listing->count())));
    m_toolbar->updateStates();
}

void MainWindow::rememberFolder(const QByteArray &folder) {
    m_visits.add(folder);
    if (folder == homeFolder() || folder == "/")
        return;
    m_recent.removeAll(folder);
    m_recent.prepend(folder);
    if (m_recent.size() > recentMost)
        m_recent.removeLast();
    m_places->setRecent(m_recent);
    saveState();
}

void MainWindow::saveState() {
    if (!m_started)
        return;
    QJsonArray recent;
    for (const QByteArray &folder : std::as_const(m_recent))
        recent.append(QString::fromLatin1(folder.toPercentEncoding("/ ")));
    m_store.state = QJsonObject{
        {u"view"_s, view()},
        {u"onePane"_s, m_onePane},
        {u"placesWidth"_s, m_placesWidth},
        {u"inspectorWidth"_s, m_inspectorWidth},
        {u"shelfWidth"_s, m_shelfWidth},
        {u"preview"_s, m_previewShown},
        {u"terminal"_s, m_terminalShown},
        {u"terminalHeight"_s, m_terminalHeight},
        {u"recent"_s, recent},
        {u"size"_s, QJsonArray{width(), height()}},
    };
    m_store.save();
}

void MainWindow::closeEvent(QCloseEvent *event) {
    if (!mayQuit()) {
        event->ignore();
        return;
    }
    saveState();
    m_visits.save();
    m_store.saveNow();
    event->accept();
}

void MainWindow::openFile(const QByteArray &path) {
    withFile(path, [this](const QByteArray &file) {
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(readable(file))))
            showProblem(this, tr("No application can open this file"), readable(nameOf(file)));
    });
}

void MainWindow::showQuickView(std::unique_ptr<ViewedFiles> files) {
    if (files->path().isEmpty())
        return;
    auto *view = new QuickView(this, std::move(files));
    connect(view, &QuickView::openWanted, this, [this](const QByteArray &path) {
        if (path == joined(active()->folder(), list()->cursorPath()))
            openPath(path);
        else
            openFromShelf(path);
    });
    connect(view, &QuickView::editWanted, this, &MainWindow::editFile);
    connect(view, &QuickView::pathWanted, this, [this, view](const QByteArray &path) {
        if (!view->followsPane())
            view->done();
        goTo(path);
    });
    if (view->followsPane())
        connect(list(), &FileList::cursorChanged, view, &QuickView::catchUp);
    connect(view, &QuickView::unlockWanted, this, [this, view](const QByteArray &path) {
        unlock(path, [view = QPointer(view), path] {
            if (view)
                view->panel()->view()->showFile(path);
        });
    });
    view->open();
}

/// Shows the folder around something, with the cursor on it.
void MainWindow::goTo(const QByteArray &path) {
    active()->open(parentOf(path), nameOf(path));
}

/// A folder opens in the pane, a file in its program.
void MainWindow::openPath(const QByteArray &path) {
    const auto row = list()->listing() && list()->cursor()
                         ? list()->listing()->entry(*list()->cursor())
                         : std::nullopt;
    if (row && path == joined(active()->folder(), list()->cursorPath()))
        emit list() -> activated(row->id);
    else if (QFileInfo(readable(path)).isDir())
        active()->open(path);
    else
        openFile(path);
}

/// In the editor from the settings, or in the program that the system opens the file with.
void MainWindow::editFile(const QByteArray &path) {
    QStringList command = QProcess::splitCommand(m_store.settings.editor);
    if (command.isEmpty()) {
        openFile(path);
        return;
    }
    const QString program = command.takeFirst();
    const bool packed = Archives::contains(active()->archive(), path);
    withFile(path, [=, this](const QByteArray &file) {
        if (!QProcess::startDetached(program, command + QStringList{readable(file)},
                                     readable(parentOf(file))))
            showProblem(this, tr("The editor could not be started"),
                        tr("%1 was not found. You can choose an editor in Settings.").arg(program));
        else if (packed)
            m_notice->show(tr("This is a copy. Changes do not go back into the archive"));
    });
}

void MainWindow::copyText(const QString &text) {
    QGuiApplication::clipboard()->setText(text);
}

// ---- Geometry ----

void MainWindow::place() {
    if (!m_toolbar)
        return;
    const int space = px(gap);
    const int edge = isMaximized() || isFullScreen() ? px(3) : px(border);
    int left = edge;
    const bool places = m_store.settings.placesShown;
    m_placesCard->setVisible(places);
    if (places) {
        const int placesWidth = qMin(px(m_placesWidth), width() / 3);
        m_placesCard->setGeometry(edge, edge, placesWidth, height() - 2 * edge);
        left += placesWidth + space;
    }
    const int bar = m_toolbar->sizeHint().height();
    m_toolbar->setGeometry(left, 0, width() - left, bar);

    const int top = bar;
    int right = width() - edge;
    const bool inspector = m_store.settings.inspectorShown;
    if (inspector) {
        const int wide = qMin(px(m_inspectorWidth), width() / 3);
        m_inspectorCard->setGeometry(right - wide, top, wide, height() - edge - top);
        right -= wide + space;
    }
    m_inspectorCard->setVisible(inspector);
    const bool shelf = m_store.settings.shelfShown;
    if (shelf) {
        const int wide = qMin(px(m_shelfWidth), width() / 4);
        m_shelfCard->setGeometry(right - wide, top, wide, height() - edge - top);
        right -= wide + space;
    }
    m_shelfCard->setVisible(shelf);
    m_shelfPeek->setUseful(!shelf);
    m_shelfEdge->setUseful(!shelf && m_store.settings.shelfAtEdge);
    const int room = right - left;
    int bottom = height() - edge;
    m_jobBar->setVisible(m_jobBar->isUseful());
    if (m_jobBar->isUseful()) {
        const int tall = m_jobBar->sizeHint().height();
        m_jobBar->setGeometry(left, bottom - tall, room, tall);
        bottom -= tall + space;
    }
    const int most = qMax(px(terminalLeast), bottom - top - space - px(paneLeast));
    const int tall = qBound(px(terminalLeast), px(m_terminalHeight), most);
    const bool covered = m_terminalShown && m_terminalLarge;
    m_terminalPlace =
        covered ? QRect(left, top, room, bottom - top) : QRect(left, bottom - tall, room, tall);
    m_terminalCard->resize(m_terminalPlace.size());
    if (m_terminalShown) {
        if (m_terminalMotion.state() != QAbstractAnimation::Running)
            m_terminalCard->move(m_terminalPlace.topLeft());
        bottom -= tall + space;
    }
    m_notice->setBottom(height() - bottom);
    m_panesArea = QRect(left, top, room, bottom - top);
    m_shelfEdge->setRoom(m_panesArea);
    for (Pane *pane : std::as_const(m_panes))
        pane->setVisible(!covered && (!m_onePane || pane == active()));
    const bool preview = m_previewShown && !m_onePane && paneCount() > 1 && !covered;
    m_previewCard->setVisible(preview);
    if (m_onePane) {
        active()->setGeometry(m_panesArea);
        return;
    }
    const QList<QRect> where = m_arrangement.places(m_panesArea, space, px(paneLeast));
    for (qsizetype i = 0; i < qMin(where.size(), m_panes.size()); ++i)
        m_panes.at(i)->setGeometry(where.at(i));
    if (preview) {
        m_previewCard->setGeometry(other()->geometry());
        other()->hide();
    }
}

void MainWindow::resizeEvent(QResizeEvent *) {
    place();
    saveState();
}

void MainWindow::changeEvent(QEvent *event) {
    if (event->type() == QEvent::WindowStateChange)
        place();
    // Other programs may have changed what a search had found. Folders are watched, this is not.
    if (event->type() == QEvent::ActivationChange && isActiveWindow()) {
        for (Pane *pane : m_panes)
            pane->lookAgain();
        m_shelf->look();
    }
    QWidget::changeEvent(event);
}

void MainWindow::paintEvent(QPaintEvent *event) {
    QPainter(this).fillRect(event->rect(), Theme::the().colors().window);
}

MainWindow::Grip MainWindow::gripAt(const QPoint &position, Qt::Edges *edges,
                                    Arrangement::Border *between) const {
    if (!isMaximized() && !isFullScreen()) {
        Qt::Edges near;
        const int corner = px(16);
        const bool atBorder = position.x() < px(border) || position.y() < px(border) ||
                              position.x() >= width() - px(border) ||
                              position.y() >= height() - px(border);
        near.setFlag(Qt::LeftEdge, position.x() < corner);
        near.setFlag(Qt::RightEdge, position.x() >= width() - corner);
        near.setFlag(Qt::TopEdge, position.y() < corner);
        near.setFlag(Qt::BottomEdge, position.y() >= height() - corner);
        if (atBorder) {
            if (edges)
                *edges = near;
            return Grip::Border;
        }
    }
    if (!m_placesCard->isHidden()) {
        const int right = m_placesCard->geometry().right();
        if (position.x() > right && position.x() <= right + px(gap) + 1)
            return Grip::PlacesWidth;
    }
    if (!m_inspectorCard->isHidden() && position.y() >= m_inspectorCard->y()) {
        const int left = m_inspectorCard->x();
        if (position.x() < left && position.x() >= left - px(gap) - 1)
            return Grip::InspectorWidth;
    }
    if (!m_shelfCard->isHidden() && position.y() >= m_shelfCard->y()) {
        const int left = m_shelfCard->x();
        if (position.x() < left && position.x() >= left - px(gap) - 1)
            return Grip::ShelfWidth;
    }
    if (m_terminalShown && !m_terminalLarge) {
        const int top = m_terminalPlace.top();
        if (position.y() < top && position.y() >= top - px(gap) - 1 &&
            position.x() >= m_terminalPlace.left() && position.x() <= m_terminalPlace.right())
            return Grip::TerminalHeight;
    }
    if (m_onePane)
        return Grip::None;
    for (const auto &one : m_arrangement.borders(m_panesArea, px(gap), px(paneLeast))) {
        if (one.where.contains(position)) {
            if (between)
                *between = one;
            return Grip::Panes;
        }
    }
    return Grip::None;
}

void MainWindow::mousePressEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton)
        return;
    Qt::Edges edges;
    m_grip = gripAt(event->position().toPoint(), &edges, &m_border);
    if (m_grip == Grip::Border) {
        m_grip = Grip::None;
        if (windowHandle())
            windowHandle()->startSystemResize(edges);
    }
}

void MainWindow::mouseMoveEvent(QMouseEvent *event) {
    const QPoint position = event->position().toPoint();
    if (m_grip == Grip::Panes) {
        m_arrangement.drag(m_border, position, m_panesArea, px(gap), px(paneLeast));
        place();
    } else if (m_grip == Grip::PlacesWidth) {
        const int wanted = qRound((position.x() - px(border)) * 100.0 / Theme::the().zoom());
        m_placesWidth = qBound(160, wanted, 480);
        place();
    } else if (m_grip == Grip::InspectorWidth) {
        const int wanted =
            qRound((width() - px(border) - position.x()) * 100.0 / Theme::the().zoom());
        m_inspectorWidth = qBound(200, wanted, 640);
        place();
    } else if (m_grip == Grip::ShelfWidth) {
        const int wanted = m_shelfCard->geometry().right() + 1 - position.x();
        m_shelfWidth = qBound(200, qRound(wanted * 100.0 / Theme::the().zoom()), 640);
        place();
    } else if (m_grip == Grip::TerminalHeight) {
        const int wanted = m_terminalPlace.bottom() + 1 - position.y();
        m_terminalHeight =
            qBound(terminalLeast, qRound(wanted * 100.0 / Theme::the().zoom()), 2000);
        place();
    } else {
        Qt::Edges edges;
        Arrangement::Border between;
        const Grip grip = gripAt(position, &edges, &between);
        Qt::CursorShape shape = Qt::ArrowCursor;
        if (grip == Grip::PlacesWidth || grip == Grip::InspectorWidth || grip == Grip::ShelfWidth ||
            (grip == Grip::Panes && between.upright))
            shape = Qt::SplitHCursor;
        else if (grip == Grip::Panes || grip == Grip::TerminalHeight)
            shape = Qt::SplitVCursor;
        else if (grip == Grip::Border) {
            const bool across = edges & (Qt::LeftEdge | Qt::RightEdge);
            const bool along = edges & (Qt::TopEdge | Qt::BottomEdge);
            const bool falling =
                edges == (Qt::LeftEdge | Qt::TopEdge) || edges == (Qt::RightEdge | Qt::BottomEdge);
            shape = across && along ? (falling ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor)
                    : across        ? Qt::SizeHorCursor
                                    : Qt::SizeVerCursor;
        }
        setCursor(shape);
    }
}

void MainWindow::mouseReleaseEvent(QMouseEvent *) {
    if (m_grip != Grip::None)
        saveState();
    m_grip = Grip::None;
}

void MainWindow::mouseDoubleClickEvent(QMouseEvent *event) {
    Arrangement::Border between;
    const Grip grip = gripAt(event->position().toPoint(), nullptr, &between);
    if (grip == Grip::Panes) {
        m_arrangement.even(between);
        place();
        saveState();
    } else if (grip == Grip::PlacesWidth) {
        m_placesWidth = 250;
        place();
        saveState();
    } else if (grip == Grip::InspectorWidth) {
        m_inspectorWidth = 290;
        place();
        saveState();
    } else if (grip == Grip::ShelfWidth) {
        m_shelfWidth = 270;
        place();
        saveState();
    } else if (grip == Grip::TerminalHeight) {
        m_terminalHeight = 260;
        place();
        saveState();
    }
}

/// Qt finds the commands by the character on the key. With another alphabet that is not always the
/// one that is meant, so what nobody wanted is looked up once more by the place of the key.
void MainWindow::keyPressEvent(QKeyEvent *event) {
    const int key = latinKey(event);
    if (key != event->key() && !Dialog::isAnyOpen()) {
        const Qt::KeyboardModifiers held = event->modifiers() & ~Qt::KeypadModifier;
        const Command *command =
            m_commands.ownerOf(QKeySequence(QKeyCombination(held, static_cast<Qt::Key>(key))));
        if (command) {
            m_commands.run(command->id);
            return;
        }
    }
    QWidget::keyPressEvent(event);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
    if (watched != m_toolbar->filter())
        return QWidget::eventFilter(watched, event);
    const bool override = event->type() == QEvent::ShortcutOverride;
    if (override || event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        const bool ends = key == Qt::Key_Tab || key == Qt::Key_Down || key == Qt::Key_Return ||
                          key == Qt::Key_Enter || key == Qt::Key_Escape;
        if (!ends)
            return false;
        if (override) {
            event->accept();
            return true;
        }
        if (key == Qt::Key_Escape)
            m_toolbar->filter()->clear();
        list()->setFocus();
        return true;
    }
    return false;
}

// ---- Menus ----

void MainWindow::showEntryMenu(const QPoint &at, bool onEntry) {
    FileList *files = list();
    const NcMarks marks = files->listing() ? files->listing()->marks() : NcMarks{};
    QString header = readable(nameOf(active()->folder()));
    QString note;
    if (onEntry && marks.count > 1) {
        header = tr("%1 items").arg(formatCount(static_cast<qint64>(marks.count)));
        note = marks.bytes > 0 ? formatSize(marks.bytes) : QString();
    } else if (onEntry && files->cursor()) {
        const auto row = files->listing()->entry(*files->cursor());
        header = row ? displayName(*row) : header;
        note = row && row->has_size ? formatSize(row->size) : QString();
    }
    auto *menu = new Menu(this, header, note);
    const auto addAll = [&](const QList<const char *> &ids) {
        bool any = false;
        for (const char *id : ids) {
            QAction *action = menu->addCommand(m_commands.find(QLatin1StringView(id)));
            any = any || action;
            if (action && QLatin1StringView(id) == "file.trash"_L1)
                Menu::setDanger(action);
        }
        if (any)
            menu->addSeparator();
    };
    const auto add = [&](std::initializer_list<const char *> ids) { addAll(ids); };
    if (onEntry) {
        const auto row = files->cursor() ? files->listing()->entry(*files->cursor()) : std::nullopt;
        if (marks.count <= 1) {
            QList<const char *> ids{"go.open"};
            if (row && !isFolderLike(*row) && active()->archive().isEmpty()) {
                // An archive can be opened in two ways.
                if (Archives::mayBeArchive(displayName(*row)) ||
                    (Archives::isName(exactName(*row)) && !m_store.settings.archivesOpened))
                    ids << "go.inside";
                else if (Archives::isName(exactName(*row)))
                    ids << "file.openOutside";
            }
            addAll(ids << "go.reveal" << "file.view" << "file.edit" << "tab.newFromFolder"
                       << "go.inOther");
        }
        if (marks.folders > 0 || (marks.count == 0 && row && row->kind == NC_KIND_FOLDER))
            add({"file.sizes"});
        add({"edit.copy", "edit.cut", "edit.paste"});
        add({"file.copy", "file.move", "file.copyHere", "shelf.add"});
        add({"archive.extractHere", "archive.extract", "archive.create"});
        if (marks.count > 1)
            add({"edit.copyName", "edit.copyPath", "file.permissions"});
        else
            add({"file.rename", "edit.copyName", "edit.copyPath", "file.permissions"});
        Menu *select = menu->addSubmenu(tr("Select"), Icon::CheckCircle);
        for (const QString &id :
             {u"mark.all"_s, u"mark.opposite"_s, u"mark.extension"_s, u"mark.none"_s})
            select->addCommand(m_commands.find(id));
        menu->addSeparator();
        add({"file.trash"});
    } else {
        add({"file.newFolder", "file.newFile"});
        Menu *tint = menu->addSubmenu(tr("Color of the Pane"), Icon::Circle);
        const auto addTint = [&](const QString &title, const QColor &color) {
            Pane *pane = active();
            QAction *action = tint->addEntry(title, Icon::None, [this, pane, color] {
                pane->setTint(color);
                saveState();
            });
            action->setCheckable(true);
            action->setChecked(pane->tint() == color);
        };
        addTint(tr("None"), {});
        addTint(tr("Red"), 0xE5484D);
        addTint(tr("Orange"), 0xE58A1F);
        addTint(tr("Yellow"), 0xD9B011);
        addTint(tr("Green"), 0x2E9E5B);
        addTint(tr("Blue"), 0x0A84FF);
        addTint(tr("Purple"), 0x8E5CE6);
        addTint(tr("Pink"), 0xE0458B);
        add({"edit.paste", "go.refresh", "go.search"});
        add({"mark.all", "mark.opposite", "mark.pattern"});
        add({"tab.new", "edit.copyFolderPath"});
    }
    files->holdStill(true);
    connect(menu, &QMenu::aboutToHide, files, [files] { files->holdStill(false); });
    menu->openAt(at);
}

void MainWindow::showColumnMenu(const QPoint &at) {
    auto *menu = new Menu(this, tr("Columns"));
    FileList *files = list();
    const auto add = [&](Column column, const QString &title) {
        const auto index = static_cast<size_t>(column);
        QAction *action = menu->addEntry(title, Icon::None, [this, files, index] {
            ColumnSetup columns = files->columns();
            columns.shown.at(index) = !columns.shown.at(index);
            files->setColumns(columns);
            saveState();
        });
        action->setCheckable(true);
        action->setChecked(files->columns().shown.at(index));
    };
    add(Column::Kind, tr("Kind"));
    add(Column::Size, tr("Size"));
    add(Column::Modified, tr("Modified"));
    menu->openAt(at);
}

void MainWindow::showPathMenu(const QByteArray &path, const QPoint &at) {
    auto *menu = new Menu(this, readable(path.size() <= 1 ? path : nameOf(path)));
    menu->addEntry(tr("Copy Path"), Icon::Link, [this, path] { copyText(readable(path)); });
    if (path.startsWith(homeFolder()))
        menu->addEntry(tr("Copy Path from Home"), Icon::Home,
                       [this, path] { copyText(readableShort(path)); });
    menu->addEntry(tr("Copy Name"), Icon::Text, [this, path] { copyText(readable(nameOf(path))); });
    menu->addSeparator();
    menu->addEntry(tr("Open in a New Tab"), Icon::Plus, [this, path] { active()->newTab(path); });
    menu->addEntry(tr("Open in Other Pane"), Icon::TwoPanes, [this, path] { other()->open(path); });
    menu->addEntry(tr("Add to Places"), Icon::Star, [this, path] { m_places->addFavorite(path); });
    menu->addSeparator();
    menu->addCommand(m_commands.find(u"go.path"_s));
    menu->openAt(at);
}

void MainWindow::showTabMenu(int index, const QPoint &at) {
    Pane *pane = active();
    const QByteArray folder = pane->tabFolder(index);
    auto *menu = new Menu(this, readable(folder.size() <= 1 ? folder : nameOf(folder)));
    menu->addEntry(tr("Copy Path"), Icon::Link, [this, folder] { copyText(readable(folder)); });
    menu->addEntry(tr("Duplicate Tab"), Icon::Copy, [pane, folder] { pane->newTab(folder); });
    menu->addEntry(tr("Open in Other Pane"), Icon::TwoPanes,
                   [this, folder] { other()->newTab(folder); });
    menu->addEntry(tr("Move to Other Pane"), Icon::Move, [this, pane, folder, index] {
        other()->newTab(folder);
        pane->closeTab(index);
    });
    menu->addSeparator();
    menu->addEntry(tr("Close Tab"), Icon::X, [pane, index] { pane->closeTab(index); });
    menu->addEntry(tr("Close Other Tabs"), Icon::X, [pane, index] { pane->closeOtherTabs(index); });
    menu->openAt(at);
}

void MainWindow::showMarksMenu(const QPoint &at) {
    auto *menu = new Menu(this);
    for (const auto *id :
         {"mark.all", "mark.none", "mark.opposite", "mark.again", "mark.pattern", "mark.unpattern",
          "mark.extension", "mark.unextension", "mark.differences"})
        menu->addCommand(m_commands.find(QLatin1StringView(id)));
    menu->openAt(at);
}

void MainWindow::showPlaceMenu(const QByteArray &folder, int favorite, const QPoint &at) {
    auto *menu = new Menu(this, folder.size() <= 1 ? tr("File System") : readable(nameOf(folder)));
    menu->addEntry(tr("Open"), Icon::FolderOpen, [this, folder] { active()->open(folder); });
    menu->addEntry(tr("Open in a New Tab"), Icon::Plus,
                   [this, folder] { active()->newTab(folder); });
    menu->addEntry(tr("Open in Other Pane"), Icon::TwoPanes,
                   [this, folder] { other()->open(folder); });
    menu->addEntry(tr("Copy Path"), Icon::Link, [this, folder] { copyText(readable(folder)); });
    if (const auto disk = m_places->removableWith(folder); disk && disk->path == folder)
        menu->addEntry(tr("Eject “%1”").arg(disk->name), Icon::Eject,
                       [this, folder] { eject(folder); });
    menu->addSeparator();
    auto &favorites = m_store.settings.favorites;
    if (favorite < 0) {
        menu->addEntry(tr("Add to Places"), Icon::Star,
                       [this, folder] { m_places->addFavorite(folder); });
    } else {
        const auto changed = [this] {
            m_store.save();
            m_places->rebuild();
        };
        menu->addEntry(tr("Rename in Places…"), Icon::Pencil, [this, favorite, folder, changed] {
            const QString now = m_store.settings.favorites.at(favorite).name;
            askForText(
                this, tr("Rename in Places"), {}, now.isEmpty() ? readable(nameOf(folder)) : now,
                tr("Save"), {},
                [this, favorite, changed](const QString &name) {
                    m_store.settings.favorites[favorite].name = name.trimmed();
                    changed();
                },
                tr("The folder itself keeps its name."));
        });
        if (favorite > 0)
            menu->addEntry(tr("Move Up"), Icon::ArrowUp, [this, favorite, changed] {
                m_store.settings.favorites.swapItemsAt(favorite, favorite - 1);
                changed();
            });
        if (favorite + 1 < favorites.size())
            menu->addEntry(tr("Move Down"), Icon::ArrowDown, [this, favorite, changed] {
                m_store.settings.favorites.swapItemsAt(favorite, favorite + 1);
                changed();
            });
        menu->addEntry(tr("Remove from Places"), Icon::X, [this, favorite, changed] {
            m_store.settings.favorites.removeAt(favorite);
            changed();
        });
    }
    menu->openAt(at);
}

/// The way up from the current folder, and Places when their panel is hidden.
void MainWindow::showTitleMenu(const QPoint &at) {
    auto *menu = new Menu(this);
    QByteArray folder = active()->folder();
    while (folder.size() > 1) {
        const QByteArray from = folder;
        folder = parentOf(folder);
        menu->addEntry(folder == homeFolder() ? tr("Home")
                       : folder.size() <= 1   ? tr("File System")
                                              : readable(nameOf(folder)),
                       Icon::FolderOpen,
                       [this, folder, from] { active()->open(folder, nameOf(from)); });
    }
    menu->addSeparator();
    menu->addCommand(m_commands.find(u"go.folder"_s));
    menu->addCommand(m_commands.find(u"go.path"_s));
    menu->openAt(at);
}

void MainWindow::showAppMenu() {
    auto *menu = new Menu(this);
    QMap<QString, Menu *> groups;
    for (const Command *command : m_commands.all()) {
        if (command->id == "app.menu"_L1)
            continue;
        Menu *&group = groups[command->group];
        if (!group)
            group = menu->addSubmenu(command->group, Icon::None);
        group->addCommand(command, true);
    }
    if (const auto *button = m_toolbar->buttonFor(u"app.menu"_s); button && button->isVisible())
        menu->openBelow(button);
    else
        menu->openAt(m_toolbar->mapToGlobal(QPoint(m_toolbar->width() / 2, m_toolbar->height())));
}

void MainWindow::showToolbarMenu(const QString &item, const QPoint &at) {
    auto *menu = new Menu(this, tr("Toolbar"));
    if (!item.isEmpty() && !ToolbarPart::isRepeated(item))
        menu->addEntry(tr("Remove “%1”").arg(toolbarItemTitle(m_commands, item)), Icon::X,
                       [this, item] {
                           QStringList items = m_store.settings.toolbar;
                           if (items.isEmpty())
                               items = Toolbar::usualItems();
                           items.removeAll(item);
                           m_store.settings.toolbar = Toolbar::stored(items);
                           m_store.save();
                           applySettings();
                       });
    menu->addCommand(m_commands.find(u"view.toolbar"_s));
    menu->openAt(at);
}

void MainWindow::askForKeys() {
    askForKeySet(this, m_commands, [this](KeySet set) {
        m_commands.useSet(set);
        m_store.settings.keySet = set;
        m_store.settings.keys = m_commands.changedKeys();
        m_store.save();
    });
}

void MainWindow::showSettings(SettingsWindow::Page page) {
    auto *window = new SettingsWindow(this, m_store, m_commands, page);
    connect(window, &SettingsWindow::changed, this, &MainWindow::applySettings);
    connect(window, &SettingsWindow::reopenWanted, this, [this, page] { showSettings(page); });
    window->open();
}

void MainWindow::showPalette() {
    auto *palette = new Palette(this, tr("Type a command"), [this](const QString &text) {
        QList<std::pair<int, Found>> scored;
        for (const Command *command : m_commands.all()) {
            if (!command->isPossible() || command->id == "app.palette"_L1)
                continue;
            const int score = qMax(matchScore(text, command->title),
                                   matchScore(text, command->group + u' ' + command->title) - 200);
            if (score > 0)
                scored.append({score,
                               {command->title, command->group, command->keyText(), command->icon,
                                [this, id = command->id] { m_commands.run(id); }}});
        }
        if (!text.isEmpty())
            std::stable_sort(scored.begin(), scored.end(),
                             [](const auto &a, const auto &b) { return a.first > b.first; });
        QList<Found> found;
        for (const auto &[score, one] : std::as_const(scored))
            found.append(one);
        return found;
    });
    palette->open();
}

void MainWindow::showGoTo() {
    auto *palette = new Palette(
        this, tr("Type a few letters of a folder, or a path"), [this](const QString &text) {
            QList<Found> found;
            QSet<QByteArray> known;
            const auto add = [&](const QByteArray &folder, Icon icon) {
                if (known.contains(folder))
                    return;
                known.insert(folder);
                found.append({folder == homeFolder() ? tr("Home")
                              : folder.size() <= 1   ? tr("File System")
                                                     : readable(nameOf(folder)),
                              readableShort(folder.size() <= 1 ? folder : parentOf(folder)),
                              {},
                              icon,
                              [this, folder] { active()->open(folder); }});
            };
            if (text.startsWith(u'/') || text.startsWith(u'~') || text.startsWith(u'.'))
                add(typedPath(text, active()->folder()), Icon::Go);
            for (const QByteArray &folder : m_visits.search(text, 40))
                if (folder != active()->folder())
                    add(folder, Icon::Clock);
            for (const Places::Entry &entry : m_places->entries())
                if (matchScore(text, entry.title) > 0)
                    add(entry.path, entry.icon);
            return found;
        });
    palette->open();
}

void MainWindow::askForPattern(bool mark) {
    static QString last = u"*"_s;
    const auto done = [this, mark](const QString &pattern) {
        last = pattern;
        list()->changeMarks([&](Listing &listing) { listing.markPattern(pattern, false, mark); });
    };
    askForText(this, mark ? tr("Select by Pattern") : tr("Deselect by Pattern"), {}, last,
               mark ? tr("Select") : tr("Deselect"), {}, done,
               tr("*.jpg; *.png selects both. *.jpg | draft* leaves the drafts out. Folders are "
                  "not selected."));
}
