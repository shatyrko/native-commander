import AppKit

/// One side of the window: tabs, the path, the list, and how much is selected.
@MainActor
final class Pane: NSObject {
    struct Tab {
        var folder: String
        var cursor = ""
        var scroll: CGFloat = 0
        var back: [String] = []
        var forward: [String] = []
        var sort = Column.name
        var isAscending = true
        var mode = ViewMode.list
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

    /// A folder was read, or it was not, with the reason.
    var onOpened: (String?) -> Void = { _ in }
    var onFolderChange: () -> Void = {}
    var onOpenFile: (String) -> Void = { _ in }
    var onActivate: () -> Void = {}
    var onStateChange: () -> Void = {}
    /// A person went from one folder to another, but not back or forward.
    var onMove: (_ from: String, _ to: String) -> Void = { _, _ in }
    var onSelectionChange: () -> Void = {}

    private static let historyLength = 100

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
        }
        view.path.onOpen = { [weak self] in self?.open($0) }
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
        watcher.onChange = { [weak self] in self?.changedOnDisk($0) }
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
        if before != folder {
            tabs[current].back.append(before)
            if tabs[current].back.count > Self.historyLength { tabs[current].back.removeFirst() }
            tabs[current].forward = []
        }
        load(folder, cursor: cursor)
        if before != folder { onMove(before, folder) }
    }

    /// Opens the folder of a file and puts the cursor on it.
    func reveal(_ path: String) {
        open(parentOf(path), cursor: nameOf(path))
    }

    /// A folder is entered, everything else is for the window.
    private func activate(_ id: UInt32) {
        guard let listing = table.listing, let file = listing.entry(id) else { return }
        let path = joined(folder, listing.path(of: id))
        // A program is a folder too, but nobody wants to look inside when they start it.
        if file.isFolderLike, !NSWorkspace.shared.isFilePackage(atPath: path) {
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
        wantedCursor = cursor
        wantedScroll = scroll
        expectedCursor = nil
        changedWhileHeld = []
        refreshing = []
        refreshAgain = []
        view.path.show(folder)
        updateTabs()

        isReading = true
        // Before reading, or a file that appears meanwhile would be missed.
        watcher.watch([folder])
        request += 1
        let now = request
        Task { [weak self] in
            // Only when it takes long: a text that flashes up says nothing.
            try? await Task.sleep(for: .milliseconds(300))
            guard let self, now == request, isReading, table.folder != folder else { return }
            table.show(nil, folder: folder)
            view.showMessage("Reading Folder…")
        }
        Task { [weak self] in
            let opened = await Listing.open(path: folder)
            guard let self, now == request else { return }
            present(folder, opened)
        }
        onFolderChange()
        onStateChange()
    }

    private func present(_ folder: String, _ opened: Listing.Opened) {
        isReading = false
        readMilliseconds = opened.milliseconds
        switch opened.result {
        case .success(let listing):
            view.showMessage(nil)
            columns.leave()
            table.show(listing, folder: folder, cursor: wantedCursor)
            columns.arrive()
            if let wantedScroll { table.scrollPosition = wantedScroll }
            watchFolders()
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
        case .other:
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
            refreshed(changed, opened)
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
        updateCount()
        if refreshAgain.remove(changed) != nil { refresh(changed) }
    }

    /// Shows the contents of a folder below its row.
    private func openInside(_ id: UInt32) {
        guard let listing = table.listing else { return }
        let path = listing.path(of: id)
        if table.mode == .columns {
            let inside = joined(folder, path)
            if !NSWorkspace.shared.isFilePackage(atPath: inside) { open(inside) }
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
                }
            case .failure:
                NSSound.beep()
            }
        }
    }

    private func watchFolders() {
        guard let listing = table.listing else { return }
        watcher.watch(
            Set(
                [folder] + listing.openedFolders.map { joined(folder, listing.path(of: $0)) }
                    + columns.folders))
    }

    func stopWatching() { watcher.stop() }

    // MARK: Going around

    var canGoUp: Bool { folder != "/" }
    var canGoBack: Bool { !tabs[current].back.isEmpty }
    var canGoForward: Bool { !tabs[current].forward.isEmpty }

    func goUp() {
        guard canGoUp else { return }
        open(parentOf(folder), cursor: nameOf(folder))
    }

    func goBack() {
        guard let to = tabs[current].back.popLast() else { return }
        tabs[current].forward.append(folder)
        load(to, cursor: parentOf(folder) == to ? nameOf(folder) : "")
    }

    func goForward() {
        guard let to = tabs[current].forward.popLast() else { return }
        tabs[current].back.append(folder)
        load(to, cursor: parentOf(folder) == to ? nameOf(folder) : "")
    }

    private var walk: Task<Void, Never>?

    /// Goes the way that another pane has gone, if there is such a folder here.
    func follow(from: String, to: String) {
        let (down, up) = (inside(of: from, to), inside(of: to, from))
        guard down != nil || up != nil else { return }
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

    // MARK: List, icons, columns

    func setMode(_ mode: ViewMode) {
        guard mode != tabs[current].mode else { return }
        tabs[current].mode = mode
        useMode()
        onStateChange()
    }

    private func useMode() {
        let mode = tabs[current].mode
        table.use(mode)
        columns.use(mode == .columns)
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
        load(tab.folder, cursor: tab.cursor, scroll: tab.scroll)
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
        closed.append(tabs.remove(at: index))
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
        view.strip.titles = tabs.map { Self.title(of: $0.folder) }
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
                folder: tab.folder, sort: (isCurrent ? table.sortColumn : tab.sort).rawValue,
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

    private func updateCount() {
        guard let listing = table.listing else {
            view.count.stringValue = ""
            return
        }
        var parts: [String] = []
        let marks = listing.marks
        // One selected file is seen anyway, but its exact size is not.
        if marks.count > 0 {
            parts.append("\(Texts.count(marks.count)) of \(Texts.count(listing.total)) selected")
            if marks.bytes > 0 { parts.append(Texts.size(marks.bytes)) }
        } else if !table.filterText.isEmpty {
            parts.append("\(Texts.count(listing.count)) of \(Texts.items(listing.total))")
        } else {
            parts.append(Texts.items(listing.total))
        }
        // Their rows are below the last one, which can be far away.
        if table.expectedCount > 0 { parts.append("\(Texts.count(table.expectedCount)) arriving") }
        if !listing.isComplete { parts.append("the folder could not be read completely") }
        view.count.stringValue = parts.joined(separator: " · ")
    }
}

/// Paths of files that the system names by URL.
enum Paths {
    /// A disk that does not answer lets this wait, so it is asked in the background.
    static func isFolder(_ path: String) async -> Bool {
        await withCheckedContinuation { continuation in
            DispatchQueue.global(qos: .userInitiated).async {
                var isFolder: ObjCBool = false
                let isThere = FileManager.default.fileExists(atPath: path, isDirectory: &isFolder)
                continuation.resume(returning: isThere && isFolder.boolValue)
            }
        }
    }

    static func of(_ url: URL) -> String {
        let path = url.path(percentEncoded: false)
        return path.count > 1 && path.hasSuffix("/") ? String(path.dropLast()) : path
    }
}
