#include "pane.h"

#include "archives.h"
#include "columns.h"
#include "folder_digest.h"
#include "format.h"
#include "path_bar.h"
#include "preview.h"
#include "search_bar.h"
#include "servers.h"
#include "tab_strip.h"
#include "theme.h"

#include <QContextMenuEvent>
#include <QFuture>
#include <QJsonArray>
#include <QPainter>
#include <QPainterPath>
#include <QPromise>
#include <QThreadPool>

using namespace Qt::StringLiterals;

namespace {

constexpr int radius = 12;
constexpr int pathHeight = 32;
constexpr int countHeight = 24;
constexpr qsizetype historyLength = 100;
/// So many searches keep what they have found while the person is elsewhere.
constexpr int searchesKept = 3;
constexpr int typingPause = 120;
/// Reading that is shorter is not mentioned: a text that flashes up says nothing.
constexpr int slowReading = 300;
/// With more entries there is no room for a README in any window.
constexpr size_t mostForReadme = 100;

/// Reads a folder on another thread; the answer comes on the thread of `context`, and not at all if
/// that is gone by then.
template<typename Answer>
void readFolder(QObject *context, const QByteArray &path, Answer &&answer) {
    auto promise = std::make_shared<QPromise<Listing::Opened>>();
    promise->future().then(context, std::forward<Answer>(answer));
    QThreadPool::globalInstance()->start([promise, path] {
        promise->start();
        promise->addResult(Listing::open(path));
        promise->finish();
    });
}

QString tabTitle(const QByteArray &folder) {
    return folder.size() <= 1 ? u"/"_s : folderTitle(folder);
}

} // namespace

Pane::Pane(QWidget *parent)
    : QWidget(parent), m_tabs{Tab{}}, m_strip(new TabStrip(this)), m_path(new PathBar(this)),
      m_searchBar(new SearchBar(this)), m_list(new FileList(this)),
      m_columns(new Columns(m_list, this)) {
    m_strip->hide();
    m_searchBar->hide();
    m_slow.setInterval(slowReading);
    connect(&m_slow, &QTimer::timeout, this, &Pane::sayThatItReads);

    connect(m_list, &FileList::focused, this, &Pane::activationWanted);
    connect(m_list, &FileList::parentWanted, this, &Pane::goUp);
    connect(m_list, &FileList::folderOpenWanted, this, &Pane::openInside);
    connect(m_list, &FileList::activated, this, [this](uint32_t id) {
        const auto row = m_list->listing()->entry(id);
        if (!row)
            return;
        const QByteArray path = joined(folder(), m_list->listing()->path(id));
        // An archive in an archive has to be taken out first, so it goes to its program.
        const bool archive = m_archivesOpened && !m_list->listing()->isPacked(id) &&
                             Archives::isName(exactName(*row));
        if (isFolderLike(*row) || archive)
            open(path);
        else
            emit fileActivated(path);
    });
    connect(m_list, &FileList::marksChanged, this, &Pane::updateCount);
    connect(m_list, &FileList::expectedChanged, this, &Pane::updateCount);
    connect(m_list, &FileList::cursorChanged, this, &Pane::updateCount);
    connect(m_list, &FileList::menuWanted, this, &Pane::entryMenuWanted);
    connect(m_list, &FileList::headerMenuWanted, this, &Pane::columnMenuWanted);
    connect(m_list, &FileList::sortChanged, this, &Pane::stateChanged);
    connect(m_list, &FileList::columnsChanged, this, &Pane::stateChanged);
    connect(m_list, &FileList::tileSideChanged, this, &Pane::stateChanged);
    connect(m_columns, &Columns::foldersChanged, this, &Pane::watchFolders);
    connect(m_columns, &Columns::dropped, m_list, &FileList::dropped);
    connect(m_columns, &Columns::folderWanted, this,
            [this](const QByteArray &folder, const QByteArray &cursor) {
                emit activationWanted();
                m_list->setFocus();
                open(folder, cursor);
            });
    connect(m_list, &FileList::released, this, [this] {
        if (std::exchange(m_foundWhileHeld, false) && tab().search)
            tab().search->list();
        const QSet<QByteArray> changed = std::exchange(m_changedWhileHeld, {});
        for (const QByteArray &folder : changed)
            folderChangedOnDisk(folder);
    });

    connect(m_path, &PathBar::folderWanted, this, [this](const QByteArray &folder) {
        // The path says where to look while the search bar is open.
        if (isSearching())
            searchIn(folder);
        else
            open(folder);
    });
    m_typing.setSingleShot(true);
    m_typing.setInterval(typingPause);
    connect(&m_typing, &QTimer::timeout, this, &Pane::runSearch);
    connect(m_searchBar, &SearchBar::activated, this, &Pane::activationWanted);
    connect(m_searchBar, &SearchBar::closeWanted, this, &Pane::closeSearch);
    connect(m_searchBar, &SearchBar::folderWanted, this, &Pane::searchIn);
    connect(m_searchBar, &SearchBar::queryChanged, this, [this](bool typing) {
        tab().query = m_searchBar->query();
        if (typing)
            m_typing.start();
        else
            runSearch();
        place();
    });
    connect(m_searchBar, &SearchBar::listWanted, this, [this] {
        if (m_typing.isActive())
            runSearch();
        m_list->setFocus();
    });
    connect(m_path, &PathBar::menuWanted, this, &Pane::pathMenuWanted);
    connect(m_path, &PathBar::finished, this, [this] { m_list->setFocus(); });

    connect(m_strip, &TabStrip::chosen, this, [this](int index) {
        emit activationWanted();
        enterTab(index);
    });
    connect(m_strip, &TabStrip::closeWanted, this, [this](int index) { closeTab(index); });
    connect(m_strip, &TabStrip::newWanted, this, [this] { newTab(folder()); });
    connect(m_strip, &TabStrip::menuWanted, this, &Pane::tabMenuWanted);
    connect(m_strip, &TabStrip::moved, this, [this](int from, int to) {
        m_tabs.move(from, to);
        if (m_current == from)
            m_current = to;
        else if (from < m_current && to >= m_current)
            --m_current;
        else if (from > m_current && to <= m_current)
            ++m_current;
        emit stateChanged();
    });

    connect(&m_watcher, &FolderWatcher::changed, this, [this](const QByteArray &path) {
        if (path != archive()) {
            folderChangedOnDisk(path);
            return;
        }
        // All that is shown comes from this file.
        reread();
        for (const QByteArray &folder : m_columns->folders())
            if (folder == path || Archives::contains(path, folder))
                folderChangedOnDisk(folder);
    });
    connect(&Theme::the(), &Theme::changed, this, [this] {
        looksChanged();
        place();
        update();
    });
}

Pane::~Pane() {
    if (!m_beingRead.isEmpty())
        Archives::stopReading(m_beingRead);
}

QByteArray Pane::archive() const {
    const Listing *listing = m_list->listing();
    return listing ? listing->archive() : QByteArray();
}

// ---- Opening folders ----

void Pane::open(const QByteArray &folder, const QByteArray &cursor) {
    if (folder.isEmpty())
        return;
    Tab &now = tab();
    if (!now.folder.isEmpty() && (now.folder != folder || now.search)) {
        remember(now.back, spot());
        now.forward.clear();
    }
    now.searching = false;
    const QByteArray from = now.folder;
    load(folder, cursor);
    if (!from.isEmpty() && from != folder)
        emit moved(from, folder);
}

void Pane::remember(QList<Spot> &spots, const Spot &spot) {
    spots.append(spot);
    if (spots.size() > historyLength)
        spots.removeFirst();
    int searches = 0;
    for (qsizetype i = spots.size() - 1; i >= 0; --i)
        if (spots.at(i).search && ++searches > searchesKept)
            spots[i].search.reset();
}

void Pane::reveal(const QByteArray &path) {
    open(parentOf(path), nameOf(path));
}

void Pane::load(const QByteArray &folder, const QByteArray &cursor, int scroll) {
    tab().folder = folder;
    tab().search.reset();
    m_wasTop = isTop(folder);
    m_wantedCursor = cursor;
    m_wantedScroll = scroll;
    giveUpReading();
    m_slow.start();
    m_beingRead = folder;
    // Before reading, or a file that appears meanwhile would be missed.
    m_watcher.watch({folder});
    const int request = m_request;
    readFolder(this, folder, [this, request, folder](const Listing::Opened &result) {
        if (request != m_request)
            return;
        if (result.code == NC_ERROR_STOPPED) {
            // Another pane has gone away from the same archive.
            load(QByteArray(folder), QByteArray(m_wantedCursor), m_wantedScroll);
            return;
        }
        m_beingRead.clear();
        present(folder, result);
    });
    emit folderChanged();
    emit stateChanged();
}

/// Whatever was asked for before is about something else now.
void Pane::giveUpReading() {
    ++m_request;
    if (!m_beingRead.isEmpty())
        Archives::stopReading(std::exchange(m_beingRead, {}));
    m_expectedCursor.clear();
    m_changedWhileHeld.clear();
    m_foundWhileHeld = false;
    m_refreshing.clear();
    m_refreshAgain.clear();
    m_typing.stop();
    m_slow.stop();
    m_reading = true;
    if (!isSearching() && m_searchBar->hasKeys())
        m_list->setFocus();
    m_searchBar->setVisible(isSearching());
    m_path->setPath(folder());
    updateTabs();
    place();
}

void Pane::sayThatItReads() {
    if (!m_reading || tab().search) {
        m_slow.stop();
        return;
    }
    if (m_list->folder() != tab().folder) {
        m_list->setRows(FileList::Rows::Folder);
        m_list->setListing(nullptr, tab().folder);
    }
    if (m_list->listing())
        return;
    // A large archive has to be read from its beginning to its end.
    const auto share = Archives::progress(tab().folder);
    m_list->setMessage(share ? tr("Reading archive… %1 %").arg(qRound(*share * 100))
                             : tr("Reading folder…"));
}

QString Pane::reasonOf(const Listing::Opened &result, const QByteArray &folder) {
    switch (result.code) {
    case NC_ERROR_PERMISSION_DENIED:
        return tr("You do not have permission to open this folder");
    case NC_ERROR_NOT_FOUND:
        return tr("“%1” does not exist").arg(readable(folder));
    case NC_ERROR_NOT_A_FOLDER:
        return tr("“%1” is not a folder").arg(readable(folder));
    default:
        return result.error;
    }
}

void Pane::present(const QByteArray &folder, const Listing::Opened &result) {
    m_columns->leave();
    m_shown.reset();
    m_list->setRows(FileList::Rows::Folder);
    applyView();
    m_reading = false;
    m_slow.stop();
    m_sizes.reset();
    m_readMilliseconds = result.milliseconds;
    m_list->setListing(result.listing, folder, m_wantedCursor);
    if (m_wantedScroll >= 0)
        m_list->setScrollPosition(m_wantedScroll);
    m_columns->arrive();
    // Never as if it were empty: the person would think the files are gone.
    if (!result.listing)
        m_list->setMessage(reasonOf(result, folder));
    watchFolders();
    updateCount();
    countNewSizes();
    lookForReadme();
    emit opened(result.error);
    if (m_refreshAgain.remove(folder))
        refresh(folder);
}

void Pane::reread() {
    if (tab().search) {
        runSearch();
        return;
    }
    if (!m_list->listing()) {
        load(folder(), m_wantedCursor);
        return;
    }
    folderChangedOnDisk(folder());
    for (const uint32_t id : m_list->listing()->openedFolders())
        folderChangedOnDisk(joined(folder(), m_list->listing()->path(id)));
}

// ---- What the folder is about ----

void Pane::setReadmeShown(bool shown) {
    if (shown == m_readmeShown)
        return;
    m_readmeShown = shown;
    lookForReadme();
}

void Pane::lookForReadme() {
    const Listing *listing = m_list->listing();
    const bool wanted = m_readmeShown && listing && !m_shown && archive().isEmpty() &&
                        listing->total() <= mostForReadme;
    const QByteArray name = wanted ? readmeIn(*listing) : QByteArray();
    if (name.isEmpty()) {
        m_list->setReadme({});
        return;
    }
    auto promise = std::make_shared<QPromise<Readme>>();
    promise->future().then(this, [this, request = m_request](const Readme &readme) {
        if (request == m_request && m_readmeShown)
            m_list->setReadme(readme);
    });
    QThreadPool::globalInstance()->start([promise, path = joined(folder(), name), name] {
        promise->start();
        promise->addResult(readReadme(path, name));
        promise->finish();
    });
}

// ---- How large folders are ----

bool Pane::canCountSizes() const {
    const Listing *listing = m_list->listing();
    return listing && listing->totalFolders() > 0 && archive().isEmpty();
}

void Pane::countSizes() {
    if (!canCountSizes())
        return;
    const Listing &listing = *m_list->listing();
    QList<QByteArray> folders;
    const auto add = [&](const std::optional<NcRow> &row) {
        if (row && row->kind == NC_KIND_FOLDER && !listing.isPacked(row->id))
            folders << listing.path(row->id);
    };
    for (const uint32_t id : listing.marks().folders > 0 ? listing.chosen() : QList<uint32_t>())
        add(listing.entry(id));
    const bool chosen = !folders.isEmpty();
    for (size_t row = 0; !chosen && row < listing.count(); ++row)
        add(listing.row(row));
    countSizesOf(folders, chosen, true);
}

void Pane::countSizesOf(const QList<QByteArray> &folders, bool otherDisks, bool far) {
    m_sizes.reset();
    m_list->sizesChanged({});
    if (folders.isEmpty())
        return;
    m_sizes = std::make_unique<FolderDigest>(
        folder(), far ? FolderDigest::Reach::Everywhere : FolderDigest::Reach::NotFar,
        FolderDigest::Inside{folders, otherDisks});
    connect(m_sizes.get(), &FolderDigest::progressed, this,
            [this, growing = QSet<QByteArray>(folders.cbegin(), folders.cend())] {
                if (!m_list->listing())
                    return;
                const bool isNew = m_sizes->takeInto(*m_list->listing());
                const bool isDone = m_sizes->isDone();
                if (isNew || isDone)
                    m_list->sizesChanged(isDone ? QSet<QByteArray>() : growing);
                // Later, because it replaces the object that says this.
                if (isDone && m_sizesAgain)
                    QMetaObject::invokeMethod(this, &Pane::countNewSizes, Qt::QueuedConnection);
            });
}

void Pane::setSizesCounted(bool always) {
    if (always == m_sizesCounted)
        return;
    m_sizesCounted = always;
    countNewSizes();
}

/// All folders whose size is not known yet, if the person wants that everywhere.
void Pane::countNewSizes() {
    if (!m_sizesCounted || !canCountSizes() || tab().search)
        return;
    m_sizesAgain = m_sizes && !m_sizes->isDone();
    if (m_sizesAgain)
        return;
    const Listing &listing = *m_list->listing();
    QList<QByteArray> folders;
    for (size_t row = 0; row < listing.count(); ++row)
        if (const auto entry = listing.row(row); entry->kind == NC_KIND_FOLDER && !entry->has_size)
            folders << listing.path(entry->id);
    if (!folders.isEmpty())
        countSizesOf(folders, false, false);
}

void Pane::expectCursor(const QByteArray &path) {
    m_expectedCursor = path;
    if (m_list->listing() && path.startsWith(folder()))
        m_list->setCursorPath(path.sliced(qMin(path.size(), joined(folder(), "x").size() - 1)));
}

void Pane::folderChangedOnDisk(const QByteArray &folder) {
    if (m_list->isHeldStill())
        m_changedWhileHeld.insert(folder);
    else
        refresh(folder);
}

/// Reads the folder of the pane or one that is opened in it again, and keeps what the person did.
void Pane::refresh(const QByteArray &changed) {
    if (m_columns->folders().contains(changed)) {
        m_columns->readAgain(changed);
        return;
    }
    // One reading at a time for a folder, or an older answer could come last and stay.
    if (m_reading || m_refreshing.contains(changed)) {
        m_refreshAgain.insert(changed);
        return;
    }
    if (!m_list->listing())
        return;
    m_refreshing.insert(changed);
    const int request = m_request;
    readFolder(this, changed, [this, request, changed](const Listing::Opened &result) {
        if (request != m_request)
            return;
        m_refreshing.remove(changed);
        if (!m_list->listing())
            return;
        if (result.code == NC_ERROR_STOPPED) {
            refresh(changed);
            return;
        }
        if (m_list->isHeldStill()) {
            m_changedWhileHeld.insert(changed);
            return;
        }
        if (changed == folder()) {
            if (result.listing) {
                m_list->refresh(result.listing);
            } else {
                m_list->setListing(nullptr, folder());
                m_list->setMessage(result.code == NC_ERROR_NOT_FOUND
                                       ? tr("This folder no longer exists")
                                       : reasonOf(result, folder()));
            }
        } else {
            Listing *listing = m_list->listing();
            const auto id = listing->find(changed.sliced(joined(folder(), "x").size() - 1));
            const QByteArray cursor = m_list->cursorPath();
            if (id && result.listing && listing->refreshFolder(*id, *result.listing))
                m_list->contentsChanged(cursor);
        }
        if (!m_expectedCursor.isEmpty())
            expectCursor(m_expectedCursor);
        watchFolders();
        updateCount();
        countNewSizes();
        if (changed == folder())
            lookForReadme();
        if (m_refreshAgain.remove(changed))
            refresh(changed);
    });
}

/// Shows the contents of a folder below its row.
void Pane::openInside(uint32_t id) {
    Listing *listing = m_list->listing();
    if (!listing)
        return;
    const QByteArray path = listing->path(id);
    const int request = m_request;
    readFolder(this, joined(folder(), path), [this, request, path](const Listing::Opened &result) {
        Listing *now = m_list->listing();
        if (request != m_request || !now || !result.listing)
            return;
        // It may have been read again meanwhile, which gives new ids.
        const auto sameFolder = now->find(path);
        if (sameFolder && now->openFolder(*sameFolder, *result.listing)) {
            m_list->contentsChanged(m_list->cursorPath());
            watchFolders();
        }
    });
}

void Pane::watchFolders() {
    QSet<QByteArray> folders;
    if (const Listing *listing = m_list->listing()) {
        if (!m_shown)
            folders.insert(folder());
        for (const uint32_t id : listing->openedFolders())
            folders.insert(joined(folder(), listing->path(id)));
    }
    folders.unite(m_columns->folders());
    QSet<QByteArray> archives;
    if (const QByteArray one = archive(); !one.isEmpty()) {
        archives.insert(one);
        folders.removeIf(
            [&](const QByteArray &path) { return path == one || Archives::contains(one, path); });
    }
    m_watcher.watch(folders, archives);
}

void Pane::goUp() {
    if (showsFound()) {
        closeSearch();
        return;
    }
    const QByteArray from = folder();
    if (!isTop(from))
        open(parentOf(from), nameOf(from));
}

void Pane::goBack() {
    if (!canGoBack())
        return;
    const Spot to = tab().back.takeLast();
    remember(tab().forward, spot());
    goTo(to);
}

void Pane::goForward() {
    if (!canGoForward())
        return;
    const Spot to = tab().forward.takeLast();
    remember(tab().back, spot());
    goTo(to);
}

void Pane::goTo(const Spot &to) {
    Tab &now = tab();
    // From a folder up to its parent, the cursor goes to that folder.
    const bool up = !now.search && !to.search && parentOf(now.folder) == to.folder;
    const QByteArray cursor = up ? nameOf(now.folder) : to.cursor;
    now.folder = to.folder;
    now.search = to.search;
    now.searching = to.search != nullptr;
    if (to.search) {
        now.query = to.search->query();
        now.searchedFrom = to.folder;
    }
    arrive(cursor);
}

void Pane::arrive(const QByteArray &cursor, int scroll) {
    const Tab &now = tab();
    if (now.searching)
        m_searchBar->setQuery(now.query);
    if (!now.search) {
        load(QByteArray(now.folder), cursor, scroll);
        return;
    }
    m_wantedCursor = cursor;
    m_wantedScroll = scroll;
    m_shown.reset();
    giveUpReading();
    now.search->list();
    now.search->lookAgain();
    emit folderChanged();
    emit stateChanged();
}

// ---- Searching ----

void Pane::startSearch(bool contents, const QString &name) {
    if (!tab().searching) {
        SearchQuery query;
        query.name = name;
        query.hidden = m_list->isHiddenShown();
        openSearch(query);
    }
    m_searchBar->takeKeys(contents);
}

void Pane::openSearch(const SearchQuery &query) {
    Tab &now = tab();
    if (!now.searching)
        now.searchedFrom = now.folder;
    now.searching = true;
    now.query = query;
    m_searchBar->setQuery(query);
    m_searchBar->show();
    place();
    runSearch();
}

void Pane::toggleFlat() {
    if (isFlat())
        closeSearch();
    else
        openSearch(SearchQuery::flat(m_list->isHiddenShown()));
}

void Pane::closeSearch() {
    Tab &now = tab();
    if (!now.searching)
        return;
    now.searching = false;
    if (now.search || now.folder != now.searchedFrom) {
        // The cursor goes to the folder in which the file was found.
        const bool same = now.folder == now.searchedFrom;
        const QByteArray found = same ? m_list->cursorPath() : QByteArray();
        load(QByteArray(now.searchedFrom), found.split('/').constFirst());
    } else {
        m_typing.stop();
        m_searchBar->hide();
        place();
    }
    m_list->setFocus();
}

void Pane::searchIn(const QByteArray &folder) {
    tab().folder = folder;
    if (tab().query.isEmpty())
        load(folder, {});
    else
        runSearch();
}

void Pane::runSearch() {
    m_typing.stop();
    Tab &now = tab();
    m_searchBar->setProblem({});
    if (now.query.isEmpty()) {
        if (now.search)
            load(QByteArray(now.folder), {});
        return;
    }
    QString problem;
    const std::shared_ptr<Search> search = Search::start(now.folder, now.query, &problem);
    if (!search) {
        m_searchBar->setProblem(problem);
        place();
        return;
    }
    if (now.search)
        now.search->stop();
    now.search = search;
    // What was found before stays in the list until the first answer.
    const Search *raw = search.get();
    connect(raw, &Search::listed, this, [this, raw](const std::shared_ptr<Listing> &listing) {
        if (tab().search.get() == raw)
            presentFound(listing);
    });
    connect(raw, &Search::progressed, this, [this, raw] {
        if (tab().search.get() == raw && m_shown.get() == raw)
            updateCount();
    });
    m_wantedCursor.clear();
    m_wantedScroll = -1;
    giveUpReading();
    m_watcher.watch({});
    emit folderChanged();
    emit stateChanged();
}

void Pane::presentFound(const std::shared_ptr<Listing> &listing) {
    const std::shared_ptr<Search> &search = tab().search;
    if (m_shown == search && m_list->listing()) {
        if (m_list->isHeldStill()) {
            m_foundWhileHeld = true;
            return;
        }
        // Whoever has not moved yet stays on the first line while more comes in.
        const Listing *before = m_list->listing();
        const auto cursor = m_list->cursor();
        const bool atStart = !cursor || before->rowOfId(*cursor) == 0;
        m_list->refresh(listing);
        if (atStart)
            if (const auto first = listing->row(0))
                m_list->setCursor(first->id);
        if (!m_expectedCursor.isEmpty())
            expectCursor(m_expectedCursor);
    } else {
        const SearchQuery &query = search->query();
        QRegularExpression wanted;
        if (!query.contents.isEmpty()) {
            wanted.setPattern(query.regex ? query.contents
                                          : QRegularExpression::escape(query.contents));
            wanted.setPatternOptions(query.caseSensitive
                                         ? QRegularExpression::NoPatternOption
                                         : QRegularExpression::CaseInsensitiveOption);
        }
        m_shown = search;
        m_sizes.reset();
        m_list->setReadme({});
        applyView();
        m_reading = false;
        m_list->setRows(
            query.contents.isEmpty() ? FileList::Rows::Found : FileList::Rows::FoundLines, wanted);
        m_list->setListing(listing, folder(), m_wantedCursor);
        if (m_wantedScroll >= 0)
            m_list->setScrollPosition(m_wantedScroll);
        emit opened({});
    }
    watchFolders();
    updateCount();
}

void Pane::lookAgain() {
    if (tab().search)
        tab().search->lookAgain();
}

void Pane::renamed(const QByteArray &from, const QByteArray &to) {
    if (tab().search)
        tab().search->renamed(from, to);
}

QString Pane::titleOf(const Tab &tab) {
    if (!tab.search)
        return tabTitle(tab.folder);
    const SearchQuery &query = tab.search->query();
    if (query.isFlat())
        return tr("All in %1").arg(tabTitle(tab.folder));
    const QString name = query.name.trimmed();
    return tr("Search: %1")
        .arg(!name.isEmpty()             ? name
             : !query.contents.isEmpty() ? query.contents
                                         : tabTitle(tab.folder));
}

void Pane::editPath() {
    m_path->startEditing();
    place();
}

// ---- Tabs ----

void Pane::leaveTab() {
    Tab &now = tab();
    now.cursor = m_list->cursorPath();
    now.scroll = m_list->scrollPosition();
    now.sort = m_list->sortColumn();
    now.order = m_list->sortOrder();
}

void Pane::enterTab(int index) {
    if (index < 0 || index >= m_tabs.size() || index == m_current)
        return;
    leaveTab();
    m_current = index;
    applyTab();
    arrive(tab().cursor, tab().scroll);
}

void Pane::applyTab() {
    applyView();
    m_list->sortBy(tab().sort, tab().order);
}

/// What a search has found comes from many folders, so it cannot stand in columns.
void Pane::applyView() {
    const bool columns = tab().view == FileList::View::Columns;
    m_list->setView(columns && m_shown ? FileList::View::List : tab().view);
    m_columns->setOn(columns && !m_shown);
    place();
}

void Pane::setView(FileList::View view) {
    if (view == tab().view)
        return;
    tab().view = view;
    if (view != FileList::View::List && m_list->listing() && !showsFound()) {
        // Only the list has a place for what is in an opened folder.
        QByteArray cursor = m_list->cursorPath();
        cursor = cursor.first(qMax<qsizetype>(0, (cursor + '/').indexOf('/')));
        for (const uint32_t id : m_list->listing()->openedFolders())
            m_list->listing()->closeFolder(id);
        m_list->contentsChanged(cursor);
    }
    applyView();
    emit stateChanged();
}

void Pane::newTab(const QByteArray &folder, bool goThere) {
    leaveTab();
    Tab added;
    added.folder = folder;
    added.sort = tab().sort;
    added.order = tab().order;
    added.view = tab().view;
    m_tabs.insert(m_current + 1, added);
    if (goThere)
        enterTab(m_current + 1);
    updateTabs();
    place();
    emit stateChanged();
}

void Pane::closeTab(int index) {
    if (index < 0)
        index = m_current;
    if (m_tabs.size() <= 1 || index >= m_tabs.size())
        return;
    leaveTab();
    m_closed.append(m_tabs.at(index));
    if (m_closed.size() > 20)
        m_closed.removeFirst();
    // Only the folder comes back; the results could take much memory until then.
    Tab &closed = m_closed.last();
    if (closed.searching)
        closed.folder = closed.searchedFrom;
    closed.search.reset();
    closed.searching = false;
    closed.back.clear();
    closed.forward.clear();
    const bool current = index == m_current;
    m_tabs.removeAt(index);
    if (index < m_current || m_current >= m_tabs.size())
        --m_current;
    if (current) {
        applyTab();
        arrive(tab().cursor, tab().scroll);
    }
    updateTabs();
    place();
    emit stateChanged();
}

void Pane::showNames() {
    m_path->setPath(folder());
    updateTabs();
    // Nothing is above a server, so the line to the folder above has to go or come.
    if (!isSearching() && m_wasTop != isTop(folder()))
        load(folder(), m_list->cursorPath());
}

void Pane::leaveDisk(const QByteArray &mounted) {
    const auto isThere = [&](const QByteArray &folder) {
        return folder == mounted || folder.startsWith(mounted + '/');
    };
    for (qsizetype i = 0; i < m_tabs.size(); ++i) {
        Tab &one = m_tabs[i];
        const auto gone = [&](const Spot &spot) { return isThere(spot.folder); };
        one.back.removeIf(gone);
        one.forward.removeIf(gone);
        if (!isThere(one.folder) && !(one.searching && isThere(one.searchedFrom)))
            continue;
        one.searching = false;
        if (i == m_current) {
            load(homeFolder(), {});
        } else {
            one.search.reset();
            one.folder = homeFolder();
            one.cursor.clear();
        }
    }
    updateTabs();
    emit stateChanged();
}

void Pane::closeOtherTabs(int index) {
    for (int other = tabCount() - 1; other >= 0; --other)
        if (other != index)
            closeTab(other);
}

void Pane::reopenTab() {
    if (m_closed.isEmpty())
        return;
    leaveTab();
    m_tabs.insert(m_current + 1, m_closed.takeLast());
    enterTab(m_current + 1);
}

void Pane::nextTab(int by) {
    const int count = tabCount();
    enterTab((m_current + by + count) % count);
}

void Pane::setTabStripAlways(bool always) {
    m_stripAlways = always;
    updateTabs();
    place();
}

void Pane::updateTabs() {
    QStringList titles;
    for (const Tab &tab : std::as_const(m_tabs))
        titles << titleOf(tab);
    m_strip->setTabs(titles, m_current);
    m_strip->setVisible(m_stripAlways || m_tabs.size() > 1);
}

// ---- Keeping it for the next start ----

QJsonObject Pane::state(bool allTabs) const {
    QJsonArray tabs;
    for (qsizetype i = 0; i < m_tabs.size(); ++i) {
        const Tab &tab = m_tabs.at(i);
        const bool current = i == m_current;
        if (!current && !allTabs)
            continue;
        const Column sort = current ? m_list->sortColumn() : tab.sort;
        const Qt::SortOrder order = current ? m_list->sortOrder() : tab.order;
        tabs.append(QJsonObject{
            {u"folder"_s,
             QString::fromLatin1(
                 (tab.searching ? tab.searchedFrom : tab.folder).toPercentEncoding("/ "))},
            {u"sort"_s, static_cast<int>(sort)},
            {u"descending"_s, order == Qt::DescendingOrder},
            {u"view"_s, static_cast<int>(tab.view)},
        });
    }
    const ColumnSetup &columns = m_list->columns();
    QJsonArray shown;
    QJsonArray widths;
    for (size_t i = 0; i < columnCount; ++i) {
        shown.append(columns.shown.at(i));
        widths.append(columns.width.at(i));
    }
    QJsonObject state{{u"tabs"_s, tabs},
                      {u"current"_s, allTabs ? m_current : 0},
                      {u"columns"_s, shown},
                      {u"widths"_s, widths},
                      {u"pictureSize"_s, m_list->tileSide()}};
    if (m_tint.isValid())
        state.insert(u"color"_s, m_tint.name());
    return state;
}

void Pane::restore(const QJsonObject &state, const QByteArray &otherwise) {
    m_tabs.clear();
    for (const QJsonValue &value : state.value("tabs"_L1).toArray()) {
        const QJsonObject from = value.toObject();
        Tab tab;
        tab.folder = QByteArray::fromPercentEncoding(from.value("folder"_L1).toString().toLatin1());
        tab.sort = static_cast<Column>(qBound(0, from.value("sort"_L1).toInt(), columnCount - 1));
        tab.order = from.value("descending"_L1).toBool() ? Qt::DescendingOrder : Qt::AscendingOrder;
        tab.view = static_cast<FileList::View>(qBound(0, from.value("view"_L1).toInt(), 2));
        if (!tab.folder.startsWith('/'))
            continue;
        if (isOnLostServer(tab.folder))
            tab.folder = otherwise;
        m_tabs.append(tab);
    }
    if (m_tabs.isEmpty()) {
        Tab tab;
        tab.folder = otherwise;
        m_tabs.append(tab);
    }
    m_current = qBound(0, state.value("current"_L1).toInt(), tabCount() - 1);

    ColumnSetup columns;
    const QJsonArray shown = state.value("columns"_L1).toArray();
    const QJsonArray widths = state.value("widths"_L1).toArray();
    for (qsizetype i = 0; i < qMin(shown.size(), static_cast<qsizetype>(columnCount)); ++i)
        columns.shown.at(static_cast<size_t>(i)) = shown.at(i).toBool();
    for (qsizetype i = 1; i < qMin(widths.size(), static_cast<qsizetype>(columnCount)); ++i)
        columns.width.at(static_cast<size_t>(i)) = qBound(48, widths.at(i).toInt(100), 420);
    m_list->setColumns(columns);
    setTint(QColor::fromString(state.value("color"_L1).toString()));
    m_list->setTileSide(state.value("pictureSize"_L1).toInt(usualTile));
    applyTab();
    load(tab().folder, {});
}

// ---- Looks ----

void Pane::setActive(bool active) {
    m_active = active;
    m_list->setActive(active);
    m_path->setOn(active);
    m_strip->setOn(active);
    update();
}

void Pane::setDestination(bool destination) {
    m_destination = destination;
    update();
}

void Pane::setKeysElsewhere(bool elsewhere) {
    m_keysElsewhere = elsewhere;
    update();
}

void Pane::looksChanged() {
    m_columns->updateLooks();
}

void Pane::setTint(const QColor &tint) {
    m_tint = tint;
    m_list->setTint(tint);
    looksChanged();
    m_path->setGround(tint.isValid() ? ground() : QColor());
    update();
}

QColor Pane::ground() const {
    return m_list->ground();
}

void Pane::updateCount() {
    m_count.clear();
    m_countRest.clear();
    if (const Listing *listing = m_list->listing()) {
        const NcMarks marks = listing->marks();
        const auto shown = static_cast<qint64>(listing->count());
        const auto total = static_cast<qint64>(listing->total());
        if (marks.count > 0) {
            m_count = tr("%1 selected").arg(formatCount(static_cast<qint64>(marks.count)));
            if (marks.bytes > 0)
                m_countRest = formatSize(marks.bytes) + u"  ·  "_s;
        }
        const bool found = m_shown != nullptr;
        if (!m_list->filter().isEmpty())
            m_countRest += (found ? tr("%1 of %2 found") : tr("%1 of %2 items"))
                               .arg(formatCount(shown), formatCount(total));
        else if (found)
            m_countRest += tr("%1 found").arg(formatCount(total));
        else
            m_countRest += total == 1 ? tr("1 item") : tr("%1 items").arg(formatCount(total));
        // Their rows are below the last one, which can be far away.
        if (const qsizetype expected = m_list->expectedCount(); expected > 0)
            m_countRest += u"  ·  "_s + tr("%1 arriving").arg(formatCount(expected));
        if (found) {
            const NcSearchProgress progress = m_shown->progress();
            if (progress.running)
                m_countRest +=
                    u"  ·  "_s + tr("looking… %1 so far")
                                     .arg(formatCount(static_cast<qint64>(progress.looked_at)));
            if (progress.cut_off)
                m_countRest += u"  ·  "_s + tr("there is more");
            if (progress.unreadable > 0)
                m_countRest +=
                    u"  ·  "_s + tr("%1 could not be read")
                                     .arg(formatCount(static_cast<qint64>(progress.unreadable)));
            m_list->setMessage(total > 0          ? QString()
                               : progress.running ? tr("Looking…")
                                                  : tr("Nothing was found"));
        }
        if (!listing->isComplete())
            m_countRest += u"  ·  "_s + tr("the folder could not be read completely");
    }
    update(0, 0, width(), topHeight());
}

int Pane::topHeight() const {
    return (m_strip->isHidden() ? px(6) : m_strip->sizeHint().height() + px(6)) + px(pathHeight) +
           px(countHeight) + px(3);
}

QRect Pane::countRect() const {
    const QFontMetrics metrics(uiFont(13, Weight::Medium));
    return {px(14), topHeight() - px(countHeight) - px(4),
            metrics.horizontalAdvance(m_count) + px(8), px(countHeight)};
}

QRect Pane::plusRect() const {
    return {m_path->geometry().right() + px(6), m_path->y(), px(28), m_path->height()};
}

void Pane::place() {
    const int margin = px(10);
    int top = px(4);
    if (!m_strip->isHidden()) {
        m_strip->setGeometry(margin, top, width() - 2 * margin, m_strip->sizeHint().height());
        top += m_strip->height();
    }
    top += px(3);
    const int room = width() - 2 * margin - (m_strip->isHidden() ? px(34) : 0);
    m_path->setGeometry(margin, top, qMin(m_path->sizeHint().width(), room),
                        m_path->sizeHint().height());
    int listTop = topHeight();
    if (!m_searchBar->isHidden()) {
        const int wide = width() - 2 * margin;
        const int tall = m_searchBar->heightFor(wide);
        m_searchBar->setGeometry(margin, listTop + px(8), wide, tall);
        listTop += tall + px(10);
    }
    m_columns->place({2, listTop, width() - 4, height() - listTop - px(8)});
}

void Pane::resizeEvent(QResizeEvent *) {
    place();
}

void Pane::paintEvent(QPaintEvent *) {
    const Colors &colors = Theme::the().colors();
    const bool painted = Theme::the().paneStyle() == Theme::PaneStyle::Painted;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF card = QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75);
    painter.setBrush(ground());
    if (painted)
        painter.setPen(QPen(colors.tint(0.10), 1));
    else
        painter.setPen(QPen(withAlpha(colors.outline, !m_active         ? 0.32
                                                      : m_keysElsewhere ? 0.6
                                                                        : 1),
                            1.5));
    painter.drawRoundedRect(card, px(radius), px(radius));

    const int top = topHeight();
    QColor ink = colors.text;
    if (painted && m_active) {
        QPainterPath shape;
        shape.addRoundedRect(card, px(radius), px(radius));
        painter.save();
        painter.setClipRect(QRect(0, 0, width(), top));
        painter.fillPath(shape, colors.accent);
        painter.restore();
        ink = colors.onAccent;
    }

    const QRect count = countRect();
    int left = count.left();
    painter.setFont(uiFont(13, Weight::Medium));
    if (!m_count.isEmpty()) {
        painter.setPen(ink);
        painter.drawText(count, Qt::AlignVCenter | Qt::AlignLeft, m_count);
        left += count.width() + px(4);
    }
    painter.setFont(uiFont(13));
    painter.setPen(painted && m_active ? withAlpha(ink, 0.85) : colors.second);
    QRect rest(left, count.top(), width() - left - px(12), count.height());
    if (m_destination && !m_active) {
        // With more than two panes nobody could know it.
        const QString text = tr("Destination");
        painter.setFont(uiFont(12, Weight::Medium));
        const int wide = painter.fontMetrics().horizontalAdvance(text) + px(28);
        const QRect mark(rest.right() - wide, rest.top() + px(2), wide, rest.height() - px(4));
        painter.setPen(Qt::NoPen);
        painter.setBrush(withAlpha(colors.accent, 0.2));
        painter.drawRoundedRect(mark, pxf(6), pxf(6));
        drawIcon(painter, QRect(mark.left() + px(4), mark.top(), px(16), mark.height()),
                 Icon::Download, pxf(12), colors.accent);
        painter.setPen(colors.text);
        painter.drawText(mark.adjusted(px(21), 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, text);
        painter.setFont(uiFont(13));
        painter.setPen(colors.second);
        rest.setRight(mark.left() - px(6));
    }
    painter.drawText(rest, Qt::AlignVCenter | Qt::AlignLeft,
                     painter.fontMetrics().elidedText(m_countRest, Qt::ElideRight, rest.width()));

    for (const int border : m_columns->borders())
        painter.fillRect(border, m_list->y(), 1, m_list->height(), colors.tint(0.09));
    if (m_strip->isHidden())
        drawIcon(painter, plusRect(), Icon::Plus, pxf(16), withAlpha(ink, 0.7));
    painter.fillRect(QRectF(1.5, top - pxf(2), width() - 3, pxf(2)),
                     m_active ? colors.accent : colors.tint(0.08));
}

void Pane::mousePressEvent(QMouseEvent *event) {
    emit activationWanted();
    if (event->button() != Qt::LeftButton)
        return;
    const QPoint position = event->position().toPoint();
    if (m_strip->isHidden() && plusRect().contains(position))
        newTab(folder());
    else if (countRect().contains(position) && !m_count.isEmpty())
        emit marksMenuWanted(mapToGlobal(countRect().bottomLeft()));
}

void Pane::contextMenuEvent(QContextMenuEvent *event) {
    emit activationWanted();
    if (countRect().contains(event->pos()))
        emit marksMenuWanted(event->globalPos());
    else
        emit entryMenuWanted(event->globalPos(), false);
}
