import AppKit

/// One side of the window: tabs, the path, the list, and how much is selected.
@MainActor
final class Pane: NSObject {
    /// Where somebody was, to go back there.
    struct Spot {
        var folder: String
        var cursor = ""
        var search: Search?
    }

    struct Tab {
        var folder: String
        var cursor = ""
        var scroll: CGFloat = 0
        var back: [Spot] = []
        var forward: [Spot] = []
        var sort = Column.name
        var isAscending = true
        var mode = ViewMode.list
        /// Whether the fields of a search are open. The search itself is there once something is typed.
        var isSearching = false
        var query = SearchQuery()
        /// Where the search began; the person can look elsewhere from there.
        var searchedFrom = ""
        var search: Search?
    }

    let view = PaneView()
    let table: FileTable
    let columns: FileColumns
    private let watcher = FolderWatcher()

    private(set) var tabs: [Tab]
    private(set) var current = 0
    private var closed: [Tab] = []
    private(set) var isReading = false
    private(set) var readMilliseconds = 0.0
    /// Counts the folders that were asked for, so that a slow answer to an older one is ignored.
    private var request = 0
    private var wantedCursor = ""
    private var wantedScroll: CGFloat?
    private var expectedCursor: String?
    private var changedWhileHeld: Set<String> = []
    private var refreshing: Set<String> = []
    private var refreshAgain: Set<String> = []
    /// The search whose results are in the list.
    private var shown: Search?
    private var foundWhileHeld = false
    /// Counts how large folders in the list are.
    var sizes: FolderDigest?
    /// Whether a small folder shows its README below its files.
    var isReadmeShown = true { didSet { if isReadmeShown != oldValue { lookForReadme() } } }
    /// Something came while they were being counted.
    var areSizesWantedAgain = false
    /// Whether that is done without anybody asking.
    var areSizesCounted = false { didSet { if areSizesCounted, !oldValue { countNewSizes() } } }
    private var typing: Task<Void, Never>?
    var search: SearchBar { view.search }
    /// The folder that is being read just now, which may be in an archive.
    private var beingRead: String?
    /// Return on an archive shows what is in it.
    var isArchiveOpened = true
    /// The archive that is shown, or in which the folder lies; empty for an ordinary folder.
    var archive: String { table.listing?.archive ?? "" }

    /// A folder was read, or it was not, with the reason.
    var onOpened: (String?) -> Void = { _ in }
    var onFolderChange: () -> Void = {}
    var onOpenFile: (String) -> Void = { _ in }
    var onActivate: () -> Void = {}
    var onStateChange: () -> Void = {}
    /// A person went from one folder to another, but not back or forward.
    var onMove: (_ from: String, _ to: String) -> Void = { _, _ in }
    var onSelectionChange: () -> Void = {}
    /// Somebody wants to give the password of the archive that this path leads to or into.
    var onUnlock: (String) -> Void = { _ in }

    private static let historyLength = 100
    /// So many searches keep what they have found while the person is elsewhere.
    private static let searchesKept = 3

    init(icons: FileIcons) {
        table = FileTable(icons: icons)
        columns = FileColumns(table: table)
        tabs = [Tab(folder: NSHomeDirectory())]
        super.init()
        view.put(table.view)
        table.view.onPlace = { [weak self] in self?.columns.place($0) }
        columns.onOpen = { [weak self] folder, name in
            self?.takeKeys()
            self?.open(folder, cursor: name)
        }
        columns.onFolders = { [weak self] in self?.watchFolders() }
        columns.info.onUnlock = { [weak self] in self?.onUnlock($0) }

        table.onFocus = { [weak self] in self?.onActivate() }
        table.onOpen = { [weak self] in self?.activate($0) }
        table.onOpenInside = { [weak self] in self?.openInside($0) }
        table.onChange = { [weak self] in
            self?.updateCount()
            self?.columns.cursorMoved()
            self?.onSelectionChange()
        }
        table.onSort = { [weak self] in
            self?.columns.sortChanged()
            self?.onStateChange()
        }
        table.onTile = { [weak self] in self?.onStateChange() }
        table.onLeave = { [weak self] in self?.goUp() }
        table.onColumns = { [weak self] in self?.onStateChange() }
        table.onRelease = { [weak self] in
            guard let self else { return }
            let changed = changedWhileHeld
            changedWhileHeld = []
            changed.forEach(changedOnDisk)
            if foundWhileHeld {
                foundWhileHeld = false
                tabs[current].search?.list()
            }
        }
        view.path.onOpen = { [weak self] folder in
            // The path says where to look while the search bar is open.
            if self?.isSearching == true { self?.searchIn(folder) } else { self?.open(folder) }
        }
        search.onActivate = { [weak self] in self?.onActivate() }
        search.onClose = { [weak self] in self?.closeSearch() }
        search.onFolder = { [weak self] in self?.searchIn($0) }
        search.onChange = { [weak self] in self?.queryChanged(isTyping: $0) }
        search.onList = { [weak self] in
            // Whoever is faster than the search does not have to wait for it.
            if self?.typing != nil { self?.runSearch() }
            self?.takeKeys()
        }
        view.path.onEditingEnd = { [weak self] in self?.takeKeys() }
        view.onClick = { [weak self] in self?.takeKeys() }
        view.strip.onChoose = { [weak self] index in
            self?.enterTab(index)
            self?.takeKeys()
        }
        view.strip.onClose = { [weak self] in self?.closeTab($0) }
        view.strip.onNew = { [weak self] in
            guard let self else { return }
            newTab(folder)
            takeKeys()
        }
        view.strip.onMove = { [weak self] in self?.moveTab(from: $0, to: $1) }
        view.strip.folderOfTab = { [weak self] index in
            self.flatMap { $0.tabs.indices.contains(index) ? $0.tabs[index].folder : nil }
        }
        watcher.onChange = { [weak self] path in
            guard let self else { return }
            if path == archive { archiveChanged() } else { changedOnDisk(path) }
        }
    }

    var folder: String { tabs[current].folder }

    func takeKeys() {
        view.window?.makeFirstResponder(table.keyView)
    }

    // MARK: Opening folders

    /// Shows a folder in the current tab. The cursor goes to the entry with this name.
    func open(_ folder: String, cursor: String = "") {
        guard !folder.isEmpty else { return }
        let before = self.folder
        if before != folder || showsFound {
            Self.remember(spot, in: &tabs[current].back)
            tabs[current].forward = []
        }
        tabs[current].isSearching = false
        load(folder, cursor: cursor)
        if before != folder { onMove(before, folder) }
    }

    private var spot: Spot {
        Spot(folder: folder, cursor: table.cursorPath ?? "", search: tabs[current].search)
    }

    private static func remember(_ spot: Spot, in spots: inout [Spot]) {
        spots.append(spot)
        if spots.count > historyLength { spots.removeFirst() }
        for index in spots.indices.filter({ spots[$0].search != nil }).dropLast(searchesKept) {
            spots[index].search = nil
        }
    }

    /// Opens the folder of a file and puts the cursor on it.
    func reveal(_ path: String) {
        open(parentOf(path), cursor: nameOf(path))
    }

    /// A folder is entered, everything else is for the window.
    private func activate(_ id: UInt32) {
        guard let listing = table.listing, let file = listing.entry(id) else { return }
        let path = joined(folder, listing.path(of: id))
        let isPacked = listing.isPacked(id)
        // An archive in an archive has to be taken out first, so it goes to its program.
        let isArchive =
            isArchiveOpened && !isPacked && !file.isFolderLike && Archives.isName(nameOf(file.name))
        // A program is a folder too, but nobody wants to look inside when they start it.
        if isArchive || (file.isFolderLike && (isPacked || !NSWorkspace.shared.isFilePackage(atPath: path))) {
            open(path)
        } else {
            onOpenFile(path)
        }
    }

    func activateCursor() {
        if let id = table.cursorID { activate(id) }
    }

    private func load(_ folder: String, cursor: String, scroll: CGFloat? = nil) {
        tabs[current].folder = folder
        tabs[current].search = nil
        wantedCursor = cursor
        wantedScroll = scroll
        forgetRequests()
        beingRead = folder
        // Before reading, or a file that appears meanwhile would be missed.
        watcher.watch([folder])
        let now = request
        Task { [weak self] in
            // Only when it takes long: a text that flashes up says nothing.
            repeat { try? await Task.sleep(for: .milliseconds(300)) } while self?.sayThatItReads(now) == true
        }
        Task { [weak self] in
            let opened = await Listing.open(path: folder)
            guard let self, now == request else { return }
            if case .failure(let failure) = opened.result, failure.kind == .stopped {
                // Another pane has gone away from the same archive.
                load(folder, cursor: wantedCursor, scroll: wantedScroll)
                return
            }
            beingRead = nil
            present(folder, opened)
        }
        onFolderChange()
        onStateChange()
    }

    /// Says whether there will be more to say.
    private func sayThatItReads(_ asked: Int) -> Bool {
        guard asked == request, isReading, tabs[current].search == nil else { return false }
        if table.folder != folder { table.show(nil, folder: folder) }
        guard table.listing == nil else { return false }
        // A large archive has to be read from its beginning to its end.
        let share = Archives.progress(folder)
        view.showMessage(share.map { "Reading Archive… \(Int($0 * 100)) %" } ?? "Reading Folder…")
        return true
    }

    /// Nobody waits any more for an archive that is still being read.
    private func stopReading() {
        if let beingRead { Archives.stopReading(beingRead) }
        beingRead = nil
    }

    /// Whatever was asked for before is about something else now.
    private func forgetRequests() {
        stopReading()
        request += 1
        isReading = true
        expectedCursor = nil
        changedWhileHeld = []
        foundWhileHeld = false
        sizes = nil
        areSizesWantedAgain = false
        refreshing = []
        refreshAgain = []
        typing?.cancel()
        typing = nil
        if !isSearching, search.hasKeys { takeKeys() }
        view.isSearchShown = isSearching
        view.path.show(folder)
        updateTabs()
    }

    private func present(_ folder: String, _ opened: Listing.Opened) {
        isReading = false
        if shown != nil {
            // The columns must not take what was found for the contents of a folder.
            shown = nil
            table.use(.folder)
            table.show(nil, folder: folder)
            useMode()
        }
        readMilliseconds = opened.milliseconds
        switch opened.result {
        case .success(let listing):
            view.showMessage(nil)
            columns.leave()
            table.show(listing, folder: folder, cursor: wantedCursor)
            columns.arrive()
            if let wantedScroll { table.scrollPosition = wantedScroll }
            watchFolders()
            countNewSizes()
            lookForReadme()
            onOpened(nil)
        case .failure(let failure):
            table.show(nil, folder: folder)
            columns.arrive()
            showFailure(failure)
            onOpened(failure.message)
        }
        updateCount()
        if refreshAgain.remove(folder) != nil { refresh(folder) }
    }

    /// Never as if the folder were empty: a person would think the files are gone.
    private func showFailure(_ failure: Listing.Failure) {
        let name = "“\(nameOf(folder))”"
        switch failure.kind {
        case .notPermitted:
            view.showMessage(
                "macOS Does Not Let Us into This Folder",
                detail: "Choose \(name) once to allow it, or allow everything in System Settings, "
                    + "under Privacy & Security, Full Disk Access.",
                buttons: [
                    ("Choose Folder…", { [weak self] in self?.askForAccess() }),
                    ("Open System Settings", { Self.openPrivacySettings() }),
                ])
        case .notFound:
            view.showMessage("\(name) Does Not Exist", detail: shortPath(folder))
        case .notAFolder:
            view.showMessage("\(name) Is Not a Folder", detail: shortPath(folder))
        case .locked:
            view.showMessage(
                "This Archive Is Protected by a Password", detail: "Even the names in it are locked.",
                buttons: [
                    ("Enter Password…", { [weak self] in if let self { onUnlock(folder) } })
                ])
        case .other, .stopped:
            view.showMessage("This Folder Cannot Be Read", detail: failure.message)
        }
    }

    /// A folder that a person chooses in the window of the system is open to the program from then on.
    private func askForAccess() {
        guard let window = view.window else { return }
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
        panel.showsHiddenFiles = true
        panel.directoryURL = URL(fileURLWithPath: folder, isDirectory: true)
        panel.prompt = "Allow"
        panel.message = "Choose the folder that Native Commander may read."
        panel.beginSheetModal(for: window) { [weak self] answer in
            guard answer == .OK, let url = panel.url else { return }
            self?.open(Paths.of(url))
        }
    }

    private static func openPrivacySettings() {
        let page = "x-apple.systempreferences:com.apple.preference.security?Privacy_AllFiles"
        if let url = URL(string: page) { NSWorkspace.shared.open(url) }
    }

    func reread() {
        if tabs[current].search != nil {
            runSearch()
            return
        }
        guard let listing = table.listing else {
            load(folder, cursor: wantedCursor)
            return
        }
        table.icons.forget(in: folder)
        changedOnDisk(folder)
        for id in listing.openedFolders { changedOnDisk(joined(folder, listing.path(of: id))) }
    }

    /// Puts the cursor on this entry as soon as it can be seen.
    func expectCursor(_ path: String?) {
        expectedCursor = path
        if let path, let name = inside(of: folder, path) { table.setCursor(name) }
    }

    /// All that is shown comes from this one file.
    private func archiveChanged() {
        let archive = archive
        reread()
        for folder in columns.folders where folder == archive || Archives.contains(archive, folder) {
            changedOnDisk(folder)
        }
    }

    private func changedOnDisk(_ changed: String) {
        if table.isHeldStill {
            changedWhileHeld.insert(changed)
        } else {
            refresh(changed)
        }
    }

    /// Reads the folder of the pane or one that is opened in it again, and keeps what the person did.
    private func refresh(_ changed: String) {
        if columns.folders.contains(changed) {
            columns.readAgain(changed)
            return
        }
        // One reading at a time for a folder, or an older answer could come last and stay.
        if isReading || refreshing.contains(changed) {
            refreshAgain.insert(changed)
            return
        }
        guard table.listing != nil else {
            // It could not be read, and perhaps it can be now.
            if changed == folder { load(folder, cursor: wantedCursor) }
            return
        }
        refreshing.insert(changed)
        let now = request
        Task { [weak self] in
            let opened = await Listing.open(path: changed)
            guard let self, now == request else { return }
            refreshing.remove(changed)
            if case .failure(let failure) = opened.result, failure.kind == .stopped {
                refresh(changed)
            } else {
                refreshed(changed, opened)
            }
        }
    }

    private func refreshed(_ changed: String, _ opened: Listing.Opened) {
        guard let listing = table.listing else { return }
        if table.isHeldStill {
            changedWhileHeld.insert(changed)
            return
        }
        if changed == folder {
            switch opened.result {
            case .success(let new): table.refresh(new)
            case .failure(let failure):
                table.show(nil, folder: folder)
                showFailure(failure)
            }
        } else if let name = inside(of: folder, changed), let id = listing.find(name),
            case .success(let new) = opened.result
        {
            let cursor = table.cursorPath
            if listing.refreshFolder(id, contents: new) { table.rowsChanged(cursor: cursor) }
        }
        if let expectedCursor, let name = inside(of: folder, expectedCursor), table.setCursor(name) {
            self.expectedCursor = nil
        }
        watchFolders()
        countNewSizes()
        if changed == folder { lookForReadme() }
        updateCount()
        if refreshAgain.remove(changed) != nil { refresh(changed) }
    }

    /// Shows the contents of a folder below its row.
    private func openInside(_ id: UInt32) {
        guard let listing = table.listing else { return }
        let path = listing.path(of: id)
        if table.mode == .columns {
            let inside = joined(folder, path)
            if listing.isPacked(id) || !NSWorkspace.shared.isFilePackage(atPath: inside) { open(inside) }
            return
        }
        let (now, full) = (request, joined(folder, path))
        Task { [weak self] in
            let opened = await Listing.open(path: full)
            // It may have been read again meanwhile, which gives new ids.
            guard let self, now == request, let listing = table.listing, let id = listing.find(path)
            else { return }
            switch opened.result {
            case .success(let contents):
                let cursor = table.cursorPath
                if listing.openFolder(id, contents: contents) {
                    table.rowsChanged(cursor: cursor)
                    watchFolders()
                    countNewSizes()
                }
            case .failure:
                NSSound.beep()
            }
        }
    }

    private func watchFolders() {
        guard let listing = table.listing else { return }
        let folders = Set(
            (shown == nil ? [folder] : []) + listing.openedFolders.map { joined(folder, listing.path(of: $0)) }
                + columns.folders)
        let archive = archive
        if archive.isEmpty {
            watcher.watch(folders)
        } else {
            watcher.watch(
                folders.filter { $0 != archive && !Archives.contains(archive, $0) }, files: [archive])
        }
    }

    /// Before the pane goes away.
    func end() {
        stopReading()
        sizes = nil
        watcher.stop()
    }

    /// The disk is not there any more, so nobody stays on it.
    func leave(disk: String) {
        let home = NSHomeDirectory()
        for index in tabs.indices {
            tabs[index].back.removeAll { isInside($0.folder, disk: disk) }
            tabs[index].forward.removeAll { isInside($0.folder, disk: disk) }
            let tab = tabs[index]
            guard isInside(tab.folder, disk: disk) || (tab.isSearching && isInside(tab.searchedFrom, disk: disk))
            else { continue }
            tabs[index].isSearching = false
            if index == current {
                load(home, cursor: "")
            } else {
                (tabs[index].folder, tabs[index].cursor, tabs[index].search) = (home, "", nil)
            }
        }
        updateTabs()
    }

    // MARK: Going around

    var canGoUp: Bool { folder != "/" || showsFound }
    var canGoBack: Bool { !tabs[current].back.isEmpty }
    var canGoForward: Bool { !tabs[current].forward.isEmpty }

    func goUp() {
        guard canGoUp else { return }
        if showsFound {
            closeSearch()
            return
        }
        open(parentOf(folder), cursor: nameOf(folder))
    }

    func goBack() {
        guard let to = tabs[current].back.popLast() else { return }
        Self.remember(spot, in: &tabs[current].forward)
        go(to)
    }

    func goForward() {
        guard let to = tabs[current].forward.popLast() else { return }
        Self.remember(spot, in: &tabs[current].back)
        go(to)
    }

    private func go(_ to: Spot) {
        // From a folder up to its parent, the cursor goes to that folder.
        let isUp = tabs[current].search == nil && to.search == nil && parentOf(folder) == to.folder
        let cursor = isUp ? nameOf(folder) : to.cursor
        tabs[current].folder = to.folder
        tabs[current].search = to.search
        tabs[current].isSearching = to.search != nil
        if let found = to.search {
            tabs[current].query = found.query
            tabs[current].searchedFrom = to.folder
        }
        arrive(cursor: cursor)
    }

    /// Shows the current tab: its folder, or what its search has found.
    private func arrive(cursor: String, scroll: CGFloat? = nil) {
        let tab = tabs[current]
        if tab.isSearching { search.show(tab.query) }
        guard let found = tab.search else {
            load(tab.folder, cursor: cursor, scroll: scroll)
            return
        }
        (wantedCursor, wantedScroll) = (cursor, scroll)
        shown = nil
        forgetRequests()
        found.list()
        found.lookAgain()
        onFolderChange()
        onStateChange()
    }

    private var walk: Task<Void, Never>?

    /// Goes the way that another pane has gone, if there is such a folder here.
    func follow(from: String, to: String) {
        let (down, up) = (inside(of: from, to), inside(of: to, from))
        guard down != nil || up != nil, !isSearching else { return }
        let before = walk
        walk = Task { [weak self] in
            // One step after the other, or the second would begin where the first has begun.
            await before?.value
            guard var folder = self?.folder else { return }
            if let up {
                for _ in up.split(separator: "/") { folder = parentOf(folder) }
            }
            if let down { folder = joined(folder, down) }
            guard folder != self?.folder, await Paths.isFolder(folder) else { return }
            self?.open(folder)
        }
    }

    // MARK: Searching

    var isSearching: Bool { tabs[current].isSearching }
    /// Whether the list has what a search has found.
    var showsFound: Bool { shown != nil }
    /// Every file of the folder and of all below it.
    var isFlat: Bool { tabs[current].search?.query.isFlat == true }

    func startSearch(contents: Bool, name: String = "") {
        if !isSearching {
            var query = SearchQuery()
            query.name = name
            query.withHidden = table.isHiddenShown
            openSearch(query)
        }
        search.takeKeys(contents: contents)
    }

    func openSearch(_ query: SearchQuery) {
        if !isSearching { tabs[current].searchedFrom = folder }
        tabs[current].isSearching = true
        tabs[current].query = query
        search.show(query)
        view.isSearchShown = true
        runSearch()
    }

    func toggleFlat() {
        if isFlat { closeSearch() } else { openSearch(.flat(withHidden: table.isHiddenShown)) }
    }

    func closeSearch() {
        guard isSearching else { return }
        let tab = tabs[current]
        tabs[current].isSearching = false
        if tab.search != nil || tab.folder != tab.searchedFrom {
            // The cursor goes to the folder in which the file was found.
            let found = tab.folder == tab.searchedFrom ? table.cursorPath ?? "" : ""
            load(tab.searchedFrom, cursor: String(found.prefix { $0 != "/" }))
        } else {
            typing?.cancel()
            typing = nil
            view.isSearchShown = false
        }
        takeKeys()
    }

    func searchIn(_ folder: String) {
        tabs[current].folder = folder
        if tabs[current].query.isEmpty { load(folder, cursor: "") } else { runSearch() }
    }

    private func queryChanged(isTyping: Bool) {
        tabs[current].query = search.query
        typing?.cancel()
        guard isTyping else {
            runSearch()
            return
        }
        typing = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(120))
            if !Task.isCancelled { self?.runSearch() }
        }
    }

    private func runSearch() {
        typing?.cancel()
        typing = nil
        let tab = tabs[current]
        search.say(nil)
        view.needsLayout = true
        guard !tab.query.isEmpty else {
            if tab.search != nil { load(tab.folder, cursor: "") }
            return
        }
        let new: Search
        do {
            new = try Search(in: tab.folder, for: tab.query)
        } catch {
            search.say((error as? Search.Problem)?.message ?? error.localizedDescription)
            return
        }
        tab.search?.stop()
        tabs[current].search = new
        // What was found before stays in the list until the first answer.
        new.onList = { [weak self, weak new] listing in
            if let self, let new, tabs[current].search === new { presentFound(listing, of: new) }
        }
        new.onProgress = { [weak self, weak new] in
            if let self, let new, tabs[current].search === new, shown === new { updateCount() }
        }
        (wantedCursor, wantedScroll) = ("", nil)
        forgetRequests()
        watcher.watch([])
        onFolderChange()
        onStateChange()
    }

    private func presentFound(_ listing: Listing, of search: Search) {
        if shown === search, table.listing != nil {
            if table.isHeldStill {
                foundWhileHeld = true
                return
            }
            // Whoever has not moved yet stays on the first line while more comes in.
            let isAtStart = table.cursorRow <= 0
            table.refresh(listing)
            if isAtStart, let first = listing[0] { table.setCursor(listing.path(of: first.id)) }
            if let expectedCursor { expectCursor(expectedCursor) }
        } else {
            shown = search
            isReading = false
            columns.leave()
            useMode()
            table.use(search.query.contents.isEmpty ? .found : .foundLines)
            table.show(listing, folder: folder, cursor: wantedCursor)
            if let wantedScroll { table.scrollPosition = wantedScroll }
            onOpened(nil)
        }
        watchFolders()
        updateCount()
    }

    /// After something was done with files, here or by another program.
    func lookAgain() { tabs[current].search?.lookAgain() }

    func renamed(_ from: String, _ to: String) { tabs[current].search?.renamed(from, to) }

    // MARK: List, icons, columns

    func setMode(_ mode: ViewMode) {
        guard mode != tabs[current].mode else { return }
        tabs[current].mode = mode
        useMode()
        onStateChange()
    }

    private func useMode() {
        let mode = tabs[current].mode
        // What a search has found comes from many folders, so it cannot stand in columns.
        let isPlain = mode == .columns && showsFound
        table.use(isPlain ? .list : mode)
        columns.use(mode == .columns && !isPlain)
    }

    // MARK: Tabs

    var isTabStripAlways = false { didSet { updateTabs() } }
    var canReopenTab: Bool { !closed.isEmpty }

    private func leaveTab() {
        tabs[current].cursor = table.cursorPath ?? ""
        tabs[current].scroll = table.scrollPosition
        tabs[current].sort = table.sortColumn
        tabs[current].isAscending = table.isAscending
    }

    private func showTab() {
        let tab = tabs[current]
        useMode()
        table.prepareSort(by: tab.sort, ascending: tab.isAscending)
        arrive(cursor: tab.cursor, scroll: tab.scroll)
    }

    func enterTab(_ index: Int) {
        guard tabs.indices.contains(index), index != current else { return }
        leaveTab()
        current = index
        showTab()
    }

    func newTab(_ folder: String, goThere: Bool = true) {
        leaveTab()
        tabs.insert(
            Tab(
                folder: folder, sort: tabs[current].sort, isAscending: tabs[current].isAscending,
                mode: tabs[current].mode),
            at: current + 1)
        if goThere { enterTab(current + 1) }
        updateTabs()
        onStateChange()
    }

    func closeTab(_ index: Int? = nil) {
        let index = index ?? current
        guard tabs.count > 1, tabs.indices.contains(index) else { return }
        leaveTab()
        var tab = tabs.remove(at: index)
        if tab.isSearching { (tab.folder, tab.isSearching, tab.search) = (tab.searchedFrom, false, nil) }
        closed.append(tab)
        if closed.count > 20 { closed.removeFirst() }
        let wasCurrent = index == current
        if index < current || current >= tabs.count { current -= 1 }
        if wasCurrent { showTab() }
        updateTabs()
        onStateChange()
    }

    func closeOtherTabs(_ index: Int) {
        for other in tabs.indices.reversed() where other != index { closeTab(other) }
    }

    func reopenTab() {
        guard let tab = closed.popLast() else { return }
        leaveTab()
        tabs.insert(tab, at: current + 1)
        enterTab(current + 1)
    }

    func nextTab(_ by: Int) {
        enterTab((current + by + tabs.count) % tabs.count)
    }

    private func moveTab(from: Int, to: Int) {
        guard tabs.indices.contains(from), tabs.indices.contains(to) else { return }
        tabs.insert(tabs.remove(at: from), at: to)
        if current == from {
            current = to
        } else if from < current, to >= current {
            current -= 1
        } else if from > current, to <= current {
            current += 1
        }
        updateTabs()
        onStateChange()
    }

    static func title(of folder: String) -> String {
        folder == "/" ? Volumes.startupName : nameOf(folder)
    }

    private func updateTabs() {
        view.strip.titles = tabs.map { tab in
            let title = Self.title(of: tab.folder)
            return tab.search?.query.title(in: title) ?? title
        }
        view.strip.current = current
        view.isStripShown = isTabStripAlways || tabs.count > 1
    }

    // MARK: Keeping it for the next start

    /// `allTabs`: not only the one that is shown.
    func state(allTabs: Bool = true) -> ViewState.Pane {
        var state = ViewState.Pane()
        state.tabs = tabs.enumerated().filter { allTabs || $0.offset == current }.map { index, tab in
            let isCurrent = index == current
            return ViewState.Tab(
                folder: tab.isSearching ? tab.searchedFrom : tab.folder, sort: (isCurrent ? table.sortColumn : tab.sort).rawValue,
                descending: !(isCurrent ? table.isAscending : tab.isAscending), mode: tab.mode)
        }
        state.current = allTabs ? current : 0
        state.hiddenColumns = table.hiddenColumns
        state.widths = table.columnWidths
        state.tint = view.tint
        state.tile = Double(table.tile)
        return state
    }

    func restore(_ state: ViewState.Pane, folder: String?) {
        view.tint = state.tint
        table.setTile(CGFloat(state.tile))
        closed = []
        table.setColumns(hidden: state.hiddenColumns, widths: state.widths)
        let before = state.tabs.filter { $0.folder.hasPrefix("/") }.map {
            Tab(
                folder: $0.folder, sort: Column(rawValue: $0.sort) ?? .name,
                isAscending: !$0.descending, mode: $0.mode)
        }
        if let folder {
            tabs = [Tab(folder: folder, mode: before.first?.mode ?? .list)]
            current = 0
        } else {
            tabs = before.isEmpty ? [Tab(folder: NSHomeDirectory())] : before
            current = min(max(0, state.current), tabs.count - 1)
        }
        showTab()
    }

    // MARK: How much there is

    func updateCount() {
        guard let listing = table.listing else {
            view.count.stringValue = ""
            return
        }
        var parts: [String] = []
        let marks = listing.marks
        // The first thing found is selected at once, which says nothing about how much was found.
        let isFinding = shown != nil && marks.count <= 1
        // One selected file is seen anyway, but its exact size is not.
        if marks.count > 0, !isFinding {
            parts.append("\(Texts.count(marks.count)) of \(Texts.count(listing.total)) selected")
            if marks.bytes > 0 { parts.append(Texts.size(marks.bytes)) }
        } else if !table.filterText.isEmpty {
            parts.append(
                "\(Texts.count(listing.count)) of "
                    + (shown == nil ? Texts.items(listing.total) : "\(Texts.count(listing.total)) found"))
        } else if shown != nil {
            parts.append("\(Texts.count(listing.total)) found")
        } else {
            parts.append(Texts.items(listing.total))
        }
        // Their rows are below the last one, which can be far away.
        if table.expectedCount > 0 { parts.append("\(Texts.count(table.expectedCount)) arriving") }
        if let progress = shown?.progress {
            if progress.running { parts.append("looking… \(Texts.count(progress.looked_at)) so far") }
            if progress.cut_off { parts.append("there is more") }
            if progress.unreadable > 0 {
                parts.append("\(Texts.count(progress.unreadable)) could not be read")
            }
            view.showMessage(
                listing.total > 0 ? nil : progress.running ? "Looking…" : "Nothing Was Found")
        }
        if !listing.isComplete { parts.append("the folder could not be read completely") }
        view.count.stringValue = parts.joined(separator: " · ")
    }
}

/// Paths of files that the system names by URL.
enum Paths {
    /// A disk that does not answer lets this wait, so it is asked in the background.
    static func isFolder(_ path: String) async -> Bool {
        await inBackground {
            var isFolder: ObjCBool = false
            let isThere = FileManager.default.fileExists(atPath: path, isDirectory: &isFolder)
            return isThere && isFolder.boolValue
        }
    }

    /// The threads of Swift tasks must not wait for a disk, so this uses a queue that is made for waiting.
    static func inBackground<T: Sendable>(_ work: @escaping @Sendable () -> T) async -> T {
        await withCheckedContinuation { continuation in
            DispatchQueue.global(qos: .userInitiated).async { continuation.resume(returning: work()) }
        }
    }

    static func of(_ url: URL) -> String {
        let path = url.path(percentEncoded: false)
        return path.count > 1 && path.hasSuffix("/") ? String(path.dropLast()) : path
    }
}
