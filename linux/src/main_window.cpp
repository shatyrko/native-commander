#include "main_window.h"

#include "dialog.h"
#include "format.h"
#include "job_panel.h"
#include "menu.h"
#include "notice.h"
#include "palette.h"
#include "quick_view.h"
#include "theme.h"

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
constexpr qsizetype recentMost = 8;

/// The card behind Places.
class SideCard : public QWidget {
public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent *) override {
        const Colors &colors = Theme::the().colors();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(colors.side);
        const bool painted = Theme::the().paneStyle() == Theme::PaneStyle::Painted;
        painter.setPen(painted ? QPen(colors.tint(0.08), 1)
                               : QPen(withAlpha(colors.outline, 0.32), 1.5));
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), px(12), px(12));
    }
    void resizeEvent(QResizeEvent *) override {
        for (QObject *child : children())
            if (auto *widget = qobject_cast<QWidget *>(child))
                widget->setGeometry(rect().adjusted(2, px(6), -2, -px(6)));
    }
};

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
    m_commands.setChangedKeys(store.settings.keys);
    m_toolbar = new Toolbar(m_commands, this);
    connect(m_toolbar, &Toolbar::closeWanted, this, &QWidget::close);
    connect(m_toolbar, &Toolbar::titleClicked, this, &MainWindow::showTitleMenu);
    m_toolbar->filter()->installEventFilter(this);
    connect(m_toolbar->filter(), &QLineEdit::textChanged, this, [this](const QString &text) {
        for (Pane *pane : m_panes)
            pane->list()->setFilter(text);
        updateFilterCount();
    });

    connect(m_places, &Places::folderWanted, this,
            [this](const QByteArray &folder) { active()->open(folder); });
    connect(m_places, &Places::keysReturned, this, [this] { list()->setFocus(); });
    connect(m_places, &Places::menuWanted, this, &MainWindow::showPlaceMenu);

    connectPane(0);
    connectPane(1);
    connectOperations();
    connect(&Theme::the(), &Theme::changed, this, [this] {
        place();
        update();
    });
    applySettings();
    resize(1280, 800);
}

void MainWindow::connectPane(int index) {
    Pane *pane = this->pane(index);
    connect(pane, &Pane::activationWanted, this, [this, index] { activate(index); });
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
    connect(pane, &Pane::columnMenuWanted, this, [this, index](const QPoint &at) {
        activate(index);
        showColumnMenu(at);
    });
    connect(pane, &Pane::pathMenuWanted, this,
            [this, index](const QByteArray &path, const QPoint &at) {
                activate(index);
                showPathMenu(path, at);
            });
    connect(pane, &Pane::tabMenuWanted, this, [this, index](int tab, const QPoint &at) {
        activate(index);
        showTabMenu(tab, at);
    });
    connect(pane, &Pane::marksMenuWanted, this, &MainWindow::showMarksMenu);
    connect(pane->list(), &FileList::marksChanged, this, &MainWindow::updateFilterCount);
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
}

void MainWindow::start(const QByteArray &left, const QByteArray &right) {
    const QJsonObject state = m_store.settings.restoreTabs ? m_store.state : QJsonObject();
    for (const QJsonValue &value : m_store.state.value("recent"_L1).toArray())
        m_recent.append(QByteArray::fromPercentEncoding(value.toString().toLatin1()));
    m_places->setRecent(m_recent);
    m_split = qBound(0.1, m_store.state.value("split"_L1).toDouble(0.5), 0.9);
    m_onePane = m_store.state.value("onePane"_L1).toBool();
    m_placesWidth = qBound(160, m_store.state.value("placesWidth"_L1).toInt(250), 480);
    const QJsonArray size = m_store.state.value("size"_L1).toArray();
    if (size.size() == 2)
        resize(qBound(560, size.at(0).toInt(), 7680), qBound(360, size.at(1).toInt(), 4320));

    const QJsonArray panes = state.value("panes"_L1).toArray();
    const auto begin = [&](int index, const QByteArray &wanted) {
        const QJsonObject before = panes.at(index).toObject();
        if (wanted.isEmpty())
            pane(index)->restore(before, homeFolder());
        else
            pane(index)->restore({{u"columns"_s, before.value("columns"_L1)},
                                  {u"widths"_s, before.value("widths"_L1)}},
                                 wanted);
    };
    begin(0, left);
    begin(1, right);
    activate(left.isEmpty() ? qBound(0, state.value("active"_L1).toInt(), 1) : 0);
    place();
    m_started = true;
}

// ---- Commands ----

void MainWindow::addCommands() {
    addFileCommands();
    addOperationCommands();
    addNavigationCommands();
    addMarkCommands();
    addViewCommands();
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
    m_commands.add(u"go.inside"_s, go, tr("Open Folder"), Icon::FolderOpen, u"Ctrl+PgDown"_s,
                   [this] {
                       // Never starts a file.
                       const auto id = list()->cursor();
                       const auto row = id ? list()->listing()->entry(*id) : std::nullopt;
                       if (row && isFolderLike(*row))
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
             [this] { showQuickView(); })
        .possible = [this] { return list()->cursor().has_value(); };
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
    m_commands.add(u"view.filter"_s, view, tr("Filter by Name"), Icon::Search, u"Ctrl+F Ctrl+S"_s,
                   [this] {
                       m_toolbar->filter()->setFocus();
                       m_toolbar->filter()->selectAll();
                   });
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
    addSort(u"sort.name"_s, tr("Sort by Name"), Column::Name, u"Ctrl+F3"_s);
    addSort(u"sort.kind"_s, tr("Sort by Extension"), Column::Kind, u"Ctrl+F4"_s);
    addSort(u"sort.modified"_s, tr("Sort by Date"), Column::Modified, u"Ctrl+F5"_s);
    addSort(u"sort.size"_s, tr("Sort by Size"), Column::Size, u"Ctrl+F6"_s);

    const QString panes = tr("Panes");
    m_commands.add(u"pane.next"_s, panes, tr("Other Pane"), Icon::Swap, u"Tab"_s,
                   [this] { activate(1 - m_active); });
    m_commands.add(u"pane.left"_s, panes, tr("Left Pane"), Icon::ArrowLeft, u"Alt+1 Alt+F1"_s,
                   [this] { activate(0); });
    m_commands.add(u"pane.right"_s, panes, tr("Right Pane"), Icon::ArrowRight, u"Alt+2 Alt+F2"_s,
                   [this] { activate(1); });
    m_commands.add(u"pane.swap"_s, panes, tr("Swap Panes"), Icon::Swap, u"Ctrl+U"_s, [this] {
        std::swap(m_panes[0], m_panes[1]);
        // Their connections know the panes by number.
        for (Pane *pane : m_panes) {
            pane->disconnect(this);
            pane->list()->disconnect(this);
        }
        connectPane(0);
        connectPane(1);
        activate(1 - m_active);
        place();
        saveState();
    });
    m_commands
        .add(u"view.onePane"_s, panes, tr("One Pane"), Icon::OnePane, u"Ctrl+Shift+1"_s,
             [this] { setOnePane(!m_onePane); })
        .on = [this] { return m_onePane; };
    m_commands.add(u"pane.equal"_s, panes, tr("Equal Pane Widths"), Icon::TwoPanes, {},
                   [this] { setSplit(0.5); });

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
    m_commands.add(u"app.menu"_s, app, tr("Menu"), Icon::Menu, u"F10"_s, [this] { showAppMenu(); });
    m_commands.add(u"app.quit"_s, app, tr("Quit"), Icon::X, u"Ctrl+Q"_s, [this] { close(); });
}

// ---- State ----

void MainWindow::activate(int index) {
    m_active = index;
    pane(index)->setActive(true);
    pane(1 - index)->setActive(false);
    if (m_onePane)
        place();
    // A field of the pane that has the keys already keeps them.
    const QWidget *keys = focusWidget();
    if (!Dialog::isAnyOpen() && !(keys && active()->isAncestorOf(keys)))
        list()->setFocus();
    updateFolder();
    updateFilterCount();
}

void MainWindow::setOnePane(bool one) {
    m_onePane = one;
    place();
    m_toolbar->updateStates();
    saveState();
}

void MainWindow::setSplit(double share) {
    m_split = qBound(0.1, share, 0.9);
    place();
    saveState();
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
        pane->setTabStripAlways(m_store.settings.tabStripAlways);
    }
    m_places->rebuild();
    place();
    if (m_toolbar)
        m_toolbar->updateStates();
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
        {u"panes"_s, QJsonArray{pane(0)->state(), pane(1)->state()}},
        {u"active"_s, m_active},
        {u"onePane"_s, m_onePane},
        {u"split"_s, m_split},
        {u"placesWidth"_s, m_placesWidth},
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
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(readable(path)))) {
        showProblem(this, tr("No application can open this file"), readable(nameOf(path)));
    }
}

void MainWindow::showQuickView() {
    if (!list()->cursor())
        return;
    auto *view = new QuickView(this, list());
    connect(view, &QuickView::openWanted, this, &MainWindow::openPath);
    connect(view, &QuickView::editWanted, this, &MainWindow::editFile);
    view->open();
}

/// A folder opens in the pane, a file in its program.
void MainWindow::openPath(const QByteArray &path) {
    if (QFileInfo(readable(path)).isDir())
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
    if (!QProcess::startDetached(program, command << readable(path), readable(parentOf(path))))
        showProblem(this, tr("The editor could not be started"),
                    tr("%1 was not found. You can choose an editor in Settings.").arg(program));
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
    const int room = width() - left - edge;
    int bottom = height() - edge;
    m_jobBar->setVisible(m_jobBar->isUseful());
    if (m_jobBar->isUseful()) {
        const int tall = m_jobBar->sizeHint().height();
        m_jobBar->setGeometry(left, bottom - tall, room, tall);
        bottom -= tall + space;
    }
    m_notice->setBottom(height() - bottom);
    pane(m_active)->show();
    pane(1 - m_active)->setVisible(!m_onePane);
    if (m_onePane) {
        active()->setGeometry(left, top, room, bottom - top);
        return;
    }
    const int least = qMin(px(paneLeast), (room - space) / 2);
    const int first = qBound(least, qRound((room - space) * m_split), room - space - least);
    pane(0)->setGeometry(left, top, first, bottom - top);
    pane(1)->setGeometry(left + first + space, top, room - space - first, bottom - top);
}

void MainWindow::resizeEvent(QResizeEvent *) {
    place();
    saveState();
}

void MainWindow::changeEvent(QEvent *event) {
    if (event->type() == QEvent::WindowStateChange)
        place();
    // Other programs may have changed what a search had found. Folders are watched, this is not.
    if (event->type() == QEvent::ActivationChange && isActiveWindow())
        for (Pane *pane : m_panes)
            pane->lookAgain();
    QWidget::changeEvent(event);
}

void MainWindow::paintEvent(QPaintEvent *event) {
    QPainter(this).fillRect(event->rect(), Theme::the().colors().window);
}

MainWindow::Grip MainWindow::gripAt(const QPoint &position, Qt::Edges *edges) const {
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
    if (!m_onePane && position.y() >= pane(0)->y() &&
        position.y() <= pane(0)->geometry().bottom() &&
        position.x() > pane(0)->geometry().right() && position.x() < pane(1)->x())
        return Grip::Split;
    return Grip::None;
}

void MainWindow::mousePressEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton)
        return;
    Qt::Edges edges;
    m_grip = gripAt(event->position().toPoint(), &edges);
    if (m_grip == Grip::Border) {
        m_grip = Grip::None;
        if (windowHandle())
            windowHandle()->startSystemResize(edges);
    }
}

void MainWindow::mouseMoveEvent(QMouseEvent *event) {
    const QPoint position = event->position().toPoint();
    if (m_grip == Grip::Split) {
        const int left = pane(0)->x();
        const int room = width() - left - px(border) - px(gap);
        double share = static_cast<double>(position.x() - px(gap) / 2 - left) / room;
        // The middle holds the border a little.
        if (qAbs(share - 0.5) * room < px(12))
            share = 0.5;
        setSplit(share);
    } else if (m_grip == Grip::PlacesWidth) {
        const int wanted = qRound((position.x() - px(border)) * 100.0 / Theme::the().zoom());
        m_placesWidth = qBound(160, wanted, 480);
        place();
    } else {
        Qt::Edges edges;
        const Grip grip = gripAt(position, &edges);
        Qt::CursorShape shape = Qt::ArrowCursor;
        if (grip == Grip::Split || grip == Grip::PlacesWidth)
            shape = Qt::SplitHCursor;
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
    const Grip grip = gripAt(event->position().toPoint());
    if (grip == Grip::Split) {
        setSplit(0.5);
    } else if (grip == Grip::PlacesWidth) {
        m_placesWidth = 250;
        place();
        saveState();
    }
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
    const auto add = [&](std::initializer_list<const char *> ids) {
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
    if (onEntry) {
        if (marks.count <= 1)
            add({"go.open", "go.reveal", "file.view", "file.edit", "tab.newFromFolder",
                 "go.inOther"});
        add({"edit.copy", "edit.cut", "edit.paste"});
        add({"file.copy", "file.move", "file.copyHere"});
        if (marks.count > 1)
            add({"edit.copyName", "edit.copyPath"});
        else
            add({"file.rename", "edit.copyName", "edit.copyPath"});
        add({"mark.all", "mark.opposite", "mark.extension", "mark.none"});
        add({"file.trash"});
    } else {
        add({"file.newFolder", "file.newFile"});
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
