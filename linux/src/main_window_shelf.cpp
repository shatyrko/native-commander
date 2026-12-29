/// The Drop Zone: files that are taken along from folder to folder, beside the panes.

#include "main_window.h"

#include "dialog.h"
#include "format.h"
#include "menu.h"
#include "notice.h"
#include "quick_view.h"
#include "shelf_edge.h"
#include "shelf_panel.h"
#include "side_card.h"

#include <QFile>
#include <QFileInfo>

using namespace Qt::StringLiterals;

using Transfer = Operations::Transfer;

void MainWindow::setUpShelf() {
    m_shelf = new Shelf(m_store, this);
    m_shelfCard = new SideCard(this);
    m_shelfPanel = new ShelfPanel(*m_shelf, m_shelfCard);
    m_shelfCard->hide();
    connect(m_shelfPanel, &ShelfPanel::hideWanted, this, [this] { setShelfShown(false); });
    connect(m_shelfPanel, &ShelfPanel::sectionWanted, this, [this] { askForSection(-1); });
    connect(m_shelfPanel, &ShelfPanel::menuWanted, this, &MainWindow::showShelfMenu);
    connect(m_shelfPanel, &ShelfPanel::whereToWanted, this, &MainWindow::showWhereTo);
    connect(m_shelfPanel->view(), &ShelfView::keysTaken, this, [this](bool taken) {
        m_shelfCard->setOn(taken);
        for (Pane *pane : std::as_const(m_panes))
            pane->setKeysElsewhere(taken);
    });
    connectShelf(m_shelfPanel->view());

    IconButton *button = m_toolbar->buttonFor(u"view.shelf"_s);
    m_shelfPeek = new ShelfPeek(*m_shelf, button, this);
    connectShelf(m_shelfPeek->view());
    m_shelfEdge = new ShelfEdge(*m_shelf, this);
    connect(m_shelfEdge, &ShelfEdge::dropped, this, &MainWindow::putOnShelf);
    const auto counted = [this, button] {
        const int count = m_shelf->count();
        button->setBadge(count > 0 ? QString::number(count) : QString());
        m_toolbar->updateStates();
    };
    connect(m_shelf, &Shelf::changed, this, counted);
    counted();
    m_shelf->look();
}

void MainWindow::connectShelf(ShelfView *view) {
    connect(view, &ShelfView::openWanted, this, &MainWindow::openFromShelf);
    connect(view, &ShelfView::viewWanted, this, [this, view] { showQuickView(viewedIn(view)); });
    connect(view, &ShelfView::keysReturned, this, [this] { list()->setFocus(); });
    connect(view, &ShelfView::removeWanted, this, &MainWindow::removeFromShelf);
    connect(view, &ShelfView::clipboardWanted, this,
            [this](const QList<QByteArray> &paths, bool cut) { putOnClipboard(paths, cut); });
    connect(view, &ShelfView::transferWanted, this, [this, view](bool move) {
        transfer(move ? Transfer::Move : Transfer::Copy, view->chosenOrAll(), active()->folder(),
                 m_store.settings.askBeforeCopy);
    });
    connect(view, &ShelfView::menuWanted, this,
            [this, view](const QPoint &at) { showShelfItemMenu(view, at); });
    connect(view, &ShelfView::sectionMenuWanted, this, &MainWindow::showSectionMenu);
}

void MainWindow::addShelfCommands() {
    const QString group = tr("Drop Zone");
    const auto any = [this] { return m_shelf->count() > 0; };
    m_commands
        .add(u"view.shelf"_s, group, tr("Drop Zone"), Icon::Shelf, u"Ctrl+Shift+D"_s,
             [this] { setShelfShown(!m_store.settings.shelfShown); })
        .on = [this] { return m_store.settings.shelfShown; };
    m_commands.add(u"shelf.focus"_s, group, tr("Move the Keys to the Drop Zone"), Icon::Shelf,
                   u"Ctrl+Alt+D"_s, [this] {
                       setShelfShown(true);
                       m_shelfPanel->view()->takeKeys();
                   });
    m_commands
        .add(u"shelf.add"_s, group, tr("Add to Drop Zone"), Icon::Shelf, u"Ctrl+D"_s,
             [this] { addToShelf(list()->chosenPaths()); })
        .possible = [this] { return !list()->chosenPaths().isEmpty(); };
    m_commands
        .add(u"shelf.copyHere"_s, group, tr("Copy Everything from the Drop Zone to This Folder"),
             Icon::Copy, {},
             [this] {
                 transfer(Transfer::Copy, m_shelf->paths(), active()->folder(),
                          m_store.settings.askBeforeCopy);
             })
        .possible = any;
    m_commands
        .add(u"shelf.moveHere"_s, group, tr("Move Everything from the Drop Zone to This Folder"),
             Icon::Move, {},
             [this] {
                 transfer(Transfer::Move, m_shelf->paths(), active()->folder(),
                          m_store.settings.askBeforeCopy);
             })
        .possible = any;
    m_commands
        .add(u"shelf.clear"_s, group, tr("Empty the Drop Zone"), Icon::X, {},
             [this] {
                 const int count = m_shelf->count();
                 m_shelf->clear();
                 shelfEmptied(count);
             })
        .possible = any;
}

void MainWindow::setShelfShown(bool shown) {
    if (shown == m_store.settings.shelfShown)
        return;
    const bool hadKeys = m_shelfPanel->view()->hasFocus();
    m_store.settings.shelfShown = shown;
    m_store.save();
    m_shelf->look();
    place();
    if (!shown && hadKeys)
        list()->setFocus();
    m_toolbar->updateStates();
}

// ---- Putting in and taking out ----

void MainWindow::addToShelf(const QList<QByteArray> &paths) {
    if (!active()->archive().isEmpty()) {
        m_notice->show(tr("Files in an archive have to be copied out first"));
        return;
    }
    putOnShelf(paths);
}

void MainWindow::putOnShelf(const QList<QByteArray> &paths) {
    if (paths.isEmpty())
        return;
    const int section = m_shelf->latest();
    const int count = m_shelf->put(paths, {section, -1});
    if (count < paths.size()) {
        m_notice->show(tr("The Drop Zone is full: it holds %1 items").arg(Shelf::mostItems));
        return;
    }
    if (m_store.settings.shelfShown || !m_store.settings.showDone)
        return;
    const QString name = m_shelf->sections().at(section).name;
    const QString where = name.isEmpty() ? tr("the Drop Zone") : u"“%1”"_s.arg(name);
    m_notice->show(count == 1 ? tr("“%1” is in %2").arg(readable(nameOf(paths.constFirst())), where)
                              : tr("%1 items are in %2").arg(formatCount(count), where),
                   tr("Show"), [this] { setShelfShown(true); });
}

void MainWindow::removeFromShelf(const QList<QByteArray> &paths) {
    m_shelf->remove(paths);
    shelfEmptied(static_cast<int>(paths.size()));
}

void MainWindow::shelfEmptied(int count) {
    if (count > 0)
        m_notice->show(count == 1
                           ? tr("Taken off the Drop Zone. The file is where it was.")
                           : tr("%1 items taken off the Drop Zone. The files are where they were.")
                                 .arg(formatCount(count)),
                       tr("Bring Back"), [this] { m_shelf->takeBack(); });
}

void MainWindow::openFromShelf(const QByteArray &path) {
    if (!QFileInfo(QFile::decodeName(path)).isDir()) {
        openFile(path);
        return;
    }
    active()->open(path);
    list()->setFocus();
}

// ---- Menus ----

/// All folders that are open in the panes, the ones that can be seen first.
QList<QByteArray> MainWindow::openFolders() const {
    QList<QByteArray> folders{active()->folder()};
    const auto add = [&](const QByteArray &folder) {
        if (!folder.isEmpty() && !folders.contains(folder))
            folders.append(folder);
    };
    if (!m_onePane)
        for (const Pane *pane : m_panes)
            add(pane->folder());
    for (const Pane *pane : m_panes)
        for (int tab = 0; tab < pane->tabCount(); ++tab)
            add(pane->tabFolder(tab));
    return folders;
}

void MainWindow::showWhereTo(bool move, const QWidget *button) {
    const QList<QByteArray> paths = m_shelfPanel->view()->chosenOrAll();
    if (paths.isEmpty())
        return;
    const QString what = paths.size() == 1 ? readable(nameOf(paths.constFirst()))
                                           : tr("%1 items").arg(formatCount(paths.size()));
    auto *menu = new Menu(this, (move ? tr("Move %1 to") : tr("Copy %1 to")).arg(what));
    for (const QByteArray &folder : openFolders())
        menu->addEntry(
            folder == homeFolder() ? tr("Home")
            : folder.size() == 1   ? u"/"_s
                                   : readable(nameOf(folder)),
            Icon::Folder,
            [this, move, paths, folder] {
                startQuietly(move ? Transfer::Move : Transfer::Copy, paths, folder);
            },
            readableShort(parentOf(folder)));
    menu->openBelow(button);
}

void MainWindow::showShelfItemMenu(ShelfView *view, const QPoint &at) {
    const QList<QByteArray> paths = view->chosen();
    if (paths.isEmpty()) {
        showShelfMenu(at);
        return;
    }
    const QByteArray path = paths.constFirst();
    const bool one = paths.size() == 1;
    auto *menu =
        new Menu(this, one ? readable(nameOf(path)) : tr("%1 items").arg(formatCount(paths.size())),
                 one ? readableShort(parentOf(path)) : QString());
    if (one) {
        menu->addEntry(tr("Open"), Icon::Go, [this, path] { openFromShelf(path); }, u"Return"_s);
        menu->addEntry(
            tr("Quick View"), Icon::Eye, [this, view] { showQuickView(viewedIn(view)); },
            u"Space"_s);
        menu->addEntry(tr("Show in Its Folder"), Icon::FolderOpen, [this, path] {
            active()->open(parentOf(path), nameOf(path));
            list()->setFocus();
        });
        menu->addSeparator();
    }
    const auto here = [&](const QString &text, Icon icon, Transfer kind, const QString &keys) {
        menu->addEntry(
            text.arg(readable(nameOf(active()->folder()))), icon,
            [this, kind, paths] {
                transfer(kind, paths, active()->folder(), m_store.settings.askBeforeCopy);
            },
            keys);
    };
    here(tr("Copy to “%1”"), Icon::Copy, Transfer::Copy, u"F5"_s);
    here(tr("Move to “%1”"), Icon::Move, Transfer::Move, u"F6"_s);
    menu->addEntry(one ? tr("Copy Path") : tr("Copy Paths"), Icon::Link, [this, paths] {
        QStringList lines;
        for (const QByteArray &each : paths)
            lines << readable(each);
        copyText(lines.join(u'\n'));
    });
    const QList<ShelfSection> &sections = m_shelf->sections();
    if (sections.size() > 1) {
        menu->addSeparator();
        Menu *others = menu->addSubmenu(tr("Move to Section"), Icon::Shelf);
        for (int i = 0; i < sections.size(); ++i)
            others->addEntry(sectionName(i), Icon::None,
                             [this, paths, i] { m_shelf->put(paths, {i, -1}); });
    }
    menu->addSeparator();
    menu->addEntry(
        tr("Take off the Drop Zone"), Icon::X, [this, paths] { removeFromShelf(paths); }, u"Del"_s);
    menu->openAt(at);
}

QString MainWindow::sectionName(int section) const {
    const QString &name = m_shelf->sections().at(section).name;
    return name.isEmpty() ? tr("Section %1").arg(section + 1) : name;
}

void MainWindow::showSectionMenu(int section, const QPoint &at) {
    auto *menu = new Menu(this, sectionName(section));
    menu->addEntry(tr("Rename…"), Icon::Rename, [this, section] { askForSection(section); });
    const QList<QByteArray> paths = m_shelf->sections().at(section).paths;
    if (!paths.isEmpty())
        menu->addEntry(tr("Empty Section"), Icon::X, [this, paths] { removeFromShelf(paths); });
    menu->addEntry(tr("Remove Section"), Icon::Trash, [this, section] {
        const auto count = static_cast<int>(m_shelf->sections().at(section).paths.size());
        m_shelf->removeSection(section);
        shelfEmptied(count);
    });
    menu->openAt(at);
}

void MainWindow::showShelfMenu(const QPoint &at) {
    auto *menu = new Menu(this, tr("Drop Zone"));
    if (m_shelf->sections().size() < Shelf::mostSections)
        menu->addEntry(tr("New Section…"), Icon::Plus, [this] { askForSection(-1); });
    if (const QList<QByteArray> missing = m_shelf->missing(); !missing.isEmpty())
        menu->addEntry(tr("Take off What Was Not Found"), Icon::Alert,
                       [this, missing] { removeFromShelf(missing); });
    menu->addCommand(m_commands.find(u"shelf.copyHere"_s));
    menu->addCommand(m_commands.find(u"shelf.moveHere"_s));
    menu->addSeparator();
    menu->addCommand(m_commands.find(u"shelf.clear"_s));
    menu->addCommand(m_commands.find(u"view.shelf"_s));
    menu->openAt(at);
}

/// The name of a new section, or another name for an old one.
void MainWindow::askForSection(int section) {
    const bool isNew = section < 0;
    askForText(
        this, isNew ? tr("New Section") : tr("Rename Section"), tr("Name"),
        isNew ? QString() : m_shelf->sections().at(section).name,
        isNew ? tr("Create") : tr("Rename"),
        [](const QString &text) {
            return text.trimmed().isEmpty() ? tr("A section needs a name") : QString();
        },
        [this, section, isNew](const QString &text) {
            if (isNew)
                m_shelf->addSection(text.trimmed());
            else
                m_shelf->renameSection(section, text.trimmed());
        });
}
