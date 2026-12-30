import AppKit
import SwiftUI

/// The window: the sidebar, the panes, the toolbar, and what belongs to all of them. The commands are in
/// WindowCommands.swift, what happens to files is in WindowFiles.swift, and the panes are in
/// WindowPanes.swift.
@MainActor
final class MainWindowController: NSWindowController {
    static let appName = "Native Commander"

    let store: Store
    let operations: Operations
    let commands = Commands()
    let icons = FileIcons()
    let sidebar: Sidebar
    let visits: Visits
    let bar: JobBarModel
    var panes: [Pane] = []
    var activeIndex = 0
    /// Files go into this pane from the active one.
    var destinationIndex = 1
    /// Only the active pane is shown, and the others wait behind it.
    var isOnePane = false
    /// The other panes go into the same folders as the active one.
    var isInStep = false
    /// What was shown before another view was chosen.
    var viewBefore: ViewState?
    var layouts: NSPopover?
    /// Tests turn this off.
    static var popoversMove = true
    let panesView: PanesView
    let terminal: TerminalPanel
    /// Opens the browser or the mail program.
    var openAddress: (URL) -> Void = { NSWorkspace.shared.open($0) }
    var endProgram: () -> Void = { NSApplication.shared.terminate(nil) }
    var connectServer: (URL, @escaping @MainActor (Servers.Outcome) -> Void) -> Void = Servers.connect
    /// The addresses of servers that have not answered yet.
    var connecting: Set<String> = []
    /// The file under the cursor is shown in place of the other pane.
    var isPreviewShown = false
    let preview = FileInfoModel()
    lazy var previewView = makePreview()
    let inspector = FileInfoModel()
    lazy var inspectorItem = makeInspector()
    var inspectorWatch: NSKeyValueObservation?
    var follow: Task<Void, Never>?
    var cursorMoved = Stopwatch()
    let shelf: Shelf
    let shelfPanel: ShelfPanel
    let shelfPeek: ShelfPeek
    let shelfEdge: ShelfEdge
    lazy var shelfItem = makeShelf()
    var shelfWatch: NSKeyValueObservation?
    /// Quick Look shows the files that are selected there, and not the ones in the pane.
    weak var previewedShelf: ShelfView?
    let splitController = NSSplitViewController()
    var settingsWindow: SettingsWindow?
    var historyWindow: HistoryWindow?
    var palette: Palette?
    var sheet: CopyModel?
    var packSheet: PackModel?
    var passwordSheet: PasswordModel?
    var permissions: PermissionsModel?
    /// Of the sheet that is open, if it is one that `open(_:for:)` has shown.
    var sheetModel: AnyObject?
    /// The list of Obsidian. Tests have their own.
    static var listOfVaults = Documents.listOfVaults
    /// The folders with notes in it that are there.
    var vaults: [String] = []
    /// Texts that are changed in a window of their own.
    var editorWindows: [EditorWindow] = []
    /// New files that are being made.
    var works: [FileWork] = []
    var ejecting: EjectModel?
    /// Plans without a window, until everything about them is known.
    var quiet: [CopyModel] = []
    /// Archives that are being made, with the pane that shall show them and where its cursor was.
    var packing: [Operations.JobID: (pane: Pane, cursor: String?)] = [:]
    /// Files are being unpacked for another program.
    var takingOut: Archives.GoOn?
    /// Files in archives that Quick Look shows, by their paths.
    var outside: [String: OutsidePreview] = [:]
    var mayQuitNow = false
    private(set) var isStarted = false
    private lazy var workspaceMenu = FillingMenu { [weak self] in self?.fillWorkspaceMenu($0) }

    /// Called when a folder was read in the active pane, with a message if that failed.
    var onOpened: (String?) -> Void = { _ in }

    let filterItem = NSSearchToolbarItem(itemIdentifier: .init("filter"))

    var table: FileTable { active.table }
    var readMilliseconds: Double { active.readMilliseconds }

    init(store: Store) {
        self.store = store
        operations = Operations(folder: store.folder)
        sidebar = Sidebar(store: store)
        visits = Visits(file: joined(store.folder, "visits"))
        bar = JobBarModel(operations)
        let barHolder = NSView(frame: NSRect(x: 0, y: 0, width: 600, height: JobBar.height))
        terminal = TerminalPanel(store: store, commands: commands)
        panesView = PanesView(bar: barHolder, below: terminal)
        shelf = Shelf(store: store)
        shelfPanel = ShelfPanel(shelf: shelf, icons: icons)
        shelfPeek = ShelfPeek(shelf: shelf, icons: icons)
        shelfEdge = ShelfEdge(shelf: shelf)

        let window = MainWindow(
            contentRect: NSRect(x: 0, y: 0, width: 1200, height: 760),
            styleMask: [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView],
            backing: .buffered, defer: false)
        super.init(window: window)
        fill(barHolder)
        connect()
        connectTerminal()
        connectShelf()
        // The panes and the commands come first: the toolbar asks at once what is selected.
        setPaneCount(2)
        place(Arrangement())
        addCommands()
        window.commands = commands
        fill(window)
        applySettings()
        observeFiles()
        if store.isKept { Archives.keepCopies(in: joined(store.folder, "taken-out")) }
        FilesOutside.onRefusal = { [weak self] in self?.outsideRefused($0) }
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("the window is made in code")
    }

    private func fill(_ window: MainWindow) {
        let content = NSViewController()
        content.view = panesView
        let side = NSSplitViewItem(sidebarWithViewController: sidebar)
        side.minimumThickness = 150
        side.maximumThickness = 360
        side.canCollapse = true
        let main = NSSplitViewItem(viewController: content)
        main.minimumThickness = 420
        splitController.addSplitViewItem(side)
        splitController.addSplitViewItem(main)
        splitController.addSplitViewItem(shelfItem)
        splitController.addSplitViewItem(inspectorItem)
        splitController.splitView.autosaveName = store.isKept ? "sides" : nil
        window.contentViewController = splitController
        window.setContentSize(NSSize(width: 1200, height: 760))
        window.contentMinSize = NSSize(width: 620, height: 320)
        window.toolbarStyle = .unified
        window.toolbar = makeToolbar()
        window.tabbingMode = .disallowed
        window.isRestorable = false
        // Otherwise AppKit looks through all views again for each row that scrolls into view.
        window.autorecalculatesKeyViewLoop = false
        window.delegate = self
        window.center()
        if store.isKept { window.setFrameAutosaveName("main") }
    }

    private func fill(_ holder: NSView) {
        let actions = JobActions(
            answer: { [weak self] in self?.answerQuestions(of: $0) },
            reveal: { [weak self] in self?.reveal($0) },
            remove: { [weak self] in self?.askToRemove($0) },
            unlock: { [weak self] in self?.unlock($0, $1) })
        let view = NSHostingView(rootView: JobBar(model: bar, actions: actions))
        // Its size comes from the window and not the other way round.
        view.sizingOptions = []
        view.frame = holder.bounds
        view.autoresizingMask = [.width, .height]
        holder.addSubview(view)
    }

    /// Panes come and go and change their places, so nothing here may remember the number of one.
    func connect(_ pane: Pane) {
        pane.table.commands = commands
        pane.onActivate = { [weak self, weak pane] in
            guard let self, let pane, pane !== active,
                let index = panes.firstIndex(where: { $0 === pane })
            else { return }
            activate(index, takeKeys: false)
        }
        pane.onOpened = { [weak self, weak pane] error in
            guard let self, let pane else { return }
            if error == nil, pane.archive.isEmpty { remember(pane.folder) }
            updateExpected()
            if pane === active { onOpened(error) }
        }
        pane.search.onAskForExtensions = { [weak self] text, done in
            self?.ask(
                "Extensions", "Only files with one of these, for example: pdf, docx, tar.gz", text: text,
                button: "Search", done)
        }
        pane.onFolderChange = { [weak self] in self?.updateFolder() }
        pane.onMove = { [weak self, weak pane] from, to in
            if let pane { self?.moved(pane, from: from, to: to) }
        }
        pane.onOpenFile = { [weak self] in self?.openFile($0) }
        pane.onUnlock = { [weak self] in self?.unlock($0) }
        pane.onStateChange = { [weak self] in self?.saveState() }
        pane.onSelectionChange = { [weak self, weak pane] in
            if let self, pane === active { selectionChanged() }
        }
        pane.table.onKey = { [weak self] in self?.pressed($0) ?? false }
        pane.table.onMenu = { [weak self] in self?.entryMenu(onEntry: $0) }
        pane.table.onRename = { [weak self, weak pane] path, name in
            if let pane { self?.rename(path, to: name, in: pane) }
        }
        pane.table.onDrop = { [weak self] in self?.dropped($0, on: $1, moving: $2) }
        pane.table.onDragToTrash = { [weak self] in self?.trash($0) }
        pane.view.path.onDrop = { [weak self] in self?.dropped($0, on: $1, moving: $2) }
        pane.view.path.onMenu = { [weak self, weak pane] path in
            pane.flatMap { self?.pathMenu(path, in: $0) }
        }
        pane.view.strip.onDrop = { [weak self] in self?.dropped($0, on: $1, moving: $2) }
        pane.view.strip.onMenu = { [weak self, weak pane] index in
            pane.flatMap { self?.tabMenu(index, in: $0) }
        }
    }

    private func connect() {
        icons.onArrival = { [weak self] in
            self?.panes.forEach {
                $0.table.refreshRows()
                $0.columns.refreshRows()
            }
            self?.shelfPanel.files.refreshRows()
            self?.shelfPeek.files.refreshRows()
            self?.showFolderInTitle()
        }
        preview.isFolderDescribed = true
        preview.onWanted = { [weak self] in self?.active.reveal($0) }
        for model in [preview, inspector] {
            model.onUnlock = { [weak self] in self?.unlock($0) }
            model.onPermissions = { [weak self] in self?.askForPermissions([$0]) }
        }
        sidebar.onOpen = { [weak self] in
            self?.makeTerminalLarge(false)
            self?.active.open($0)
        }
        sidebar.onConnect = { [weak self] in self?.connect($0) }
        sidebar.onDrop = { [weak self] in self?.dropped($0, on: $1, moving: $2) }
        sidebar.onKeysReturned = { [weak self] in self?.active.takeKeys() }
        sidebar.onMenu = { [weak self] in self?.placeMenu($0) }
        sidebar.onEject = { [weak self] in self?.eject($0, $1) }
        panesView.onMove = { [weak self] in self?.saveState() }
        operations.onChange = { [weak self] in self?.operationsChanged() }
        operations.onFinish = { [weak self] in self?.jobFinished($0) }
        bar.onChange = { [weak self] in self?.updateBar() }
        store.onSettingsChange = { [weak self] in self?.applySettings(before: $0) }
    }

    /// Shows what was open last time, or these folders.
    func start(folders: [String] = []) {
        let before = store.state.view
        // The panes stand as before, also if they shall start in the home folder.
        let arrangement = before.arrangement.count < folders.count ? Arrangement() : before.arrangement
        setPaneCount(arrangement.count)
        for (index, pane) in panes.enumerated() {
            var state = before.panes.indices.contains(index) ? before.panes[index] : .init()
            if !store.settings.restoreTabs { state.tabs = [] }
            let folder = folders.indices.contains(index) ? fullPath(folders[index]) : nil
            pane.restore(state, folder: folder)
        }
        isOnePane = store.state.onePane && panes.count > 1
        isInStep = before.inStep
        isPreviewShown = before.preview && panes.count > 1
        inspectorItem.isCollapsed = !store.state.inspector
        shelfItem.isCollapsed = !store.state.shelf
        activeIndex = folders.isEmpty ? min(max(0, before.active), panes.count - 1) : 0
        destinationIndex = before.destination
        place(arrangement)
        panesView.belowHeight = store.state.terminalHeight
        if store.state.terminal { showTerminal(true) }
        activate(activeIndex)
        isStarted = true
    }

    private func fullPath(_ path: String) -> String {
        typedPath(path, from: FileManager.default.currentDirectoryPath)
    }

    /// Reads the folder in the background and shows it when it is there.
    func openFolder(_ path: String) { active.open(fullPath(path)) }

    // MARK: What is open

    func updateFolder() {
        guard let window else { return }
        window.title = Pane.title(of: active.folder)
        window.subtitle = active.folder == "/" ? "" : shortPath(parentOf(active.folder))
        showFolderInTitle()
        sidebar.show(active.folder)
    }

    /// The title bar draws the icon of the folder, so it has to wait for the icon service too.
    private func showFolderInTitle() {
        // In an archive it is the icon of that, which can be dragged away like a folder.
        let folder = active.folder
        let archive = Archives.isName(nameOf(folder)) ? folder : Archives.named(in: folder)
        let url = URL(fileURLWithPath: archive ?? folder, isDirectory: archive == nil)
        if icons.isServiceReady, window?.representedURL != url { window?.representedURL = url }
    }

    private func remember(_ folder: String) {
        visits.add(folder)
        var recent = store.state.recent.filter { $0 != folder }
        recent.insert(folder, at: 0)
        store.state.recent = Array(recent.prefix(20))
        store.save()
        if store.settings.recentShown { sidebar.rebuild() }
    }

    func saveState() {
        guard isStarted else { return }
        store.state.view = view()
        store.state.onePane = isOnePane
        store.state.inspector = isInspectorShown
        store.state.shelf = isShelfShown
        store.state.terminal = isTerminalShown
        store.state.terminalHeight = panesView.belowHeight
        store.save()
    }

    /// Before the program ends, by the window or by the menu.
    func end() {
        guard isStarted else { return }
        saveState()
        isStarted = false
        store.saveNow()
        if store.isKept { visits.save() }
        panes.forEach { $0.end() }
        terminal.end()
        shelfPeek.close()
        historyWindow?.close()
        editorWindows.forEach { $0.close() }
        takingOut?.stop()
        works.forEach { $0.stop() }
        forgetOutside()
        operations.close()
        if store.isKept { Archives.removeCopies() }
    }

    func use(_ settings: Settings, in pane: Pane) {
        pane.table.showHidden(settings.hiddenShown)
        pane.table.arePicturesShown = settings.picturesShown
        pane.table.use(textSize: settings.textSize, striped: settings.striped)
        pane.columns.updateLooks(textSize: settings.textSize, hiddenShown: settings.hiddenShown)
        pane.isTabStripAlways = settings.tabStripAlways
        pane.isArchiveOpened = settings.archivesOpened
        pane.areSizesCounted = settings.sizesCounted
        pane.isReadmeShown = settings.readmeShown
        pane.view.style = settings.paneStyle
        pane.view.looksChanged()
    }

    func applySettings(before: Settings? = nil) {
        let settings = store.settings
        let areColorsNew = Looks.shared.use(settings) || before == nil
        for pane in panes { use(settings, in: pane) }
        terminal.applySettings()
        if areColorsNew {
            window?.backgroundColor = Look.now.window
            for pane in panes {
                pane.table.refreshRows()
                pane.columns.refreshRows()
            }
            terminal.looksChanged()
            sidebar.looksChanged()
            shelfPanel.needsDisplay = true
            editors.forEach { $0.restyle() }
        }
        NSApplication.shared.appearance =
            switch settings.mode {
            case .auto: nil
            case .light: NSAppearance(named: .aqua)
            case .dark: NSAppearance(named: .darkAqua)
            }
        if before?.favorites != settings.favorites || before?.recentShown != settings.recentShown
            || before?.servers != settings.servers
        {
            sidebar.rebuild()
        }
        if before?.keys != settings.keys {
            commands.use(settings.keys)
            NSApplication.shared.mainMenu = MainMenu.make(
                appName: Self.appName, commands: commands, workspaces: workspaceMenu)
        }
    }

    // MARK: The filter

    var filterText: String {
        get { filterItem.searchField.stringValue }
        set {
            filterItem.searchField.stringValue = newValue
            panes.forEach { $0.table.filter(newValue) }
        }
    }

    @objc func filterChanged(_ sender: NSSearchField) {
        panes.forEach { $0.table.filter(sender.stringValue) }
    }

    // MARK: Keys

    /// A key that the list does not need for itself.
    private func pressed(_ event: NSEvent) -> Bool {
        guard let key = Key(event) else { return false }
        if key.text == "escape", table.listing?.marks.count ?? 0 <= 1, !filterText.isEmpty {
            filterText = ""
            return true
        }
        if key.text == "escape", table.listing?.marks.count ?? 0 <= 1, active.isSearching {
            active.closeSearch()
            return true
        }
        if key.text == "return", store.settings.returnKey == .renames {
            commands.run("file.rename")
            return true
        }
        guard let command = commands.command(for: key) else { return false }
        if !commands.run(command) {
            if command.isPossible(), command.isForbidden() {
                bar.say("Files inside an archive cannot be changed")
            } else {
                NSSound.beep()
            }
        }
        return true
    }
}

// MARK: - The toolbar

extension MainWindowController: NSToolbarDelegate {
    private static let usual = [
        "go.back", "go.forward", "view.layouts", "file.copy", "file.move", "file.newFolder", "file.view",
        "file.trash",
    ]
    private static let more = [
        "go.up", "go.home", "go.refresh", "go.folder", "file.newFile", "file.rename", "file.edit",
        "file.info", "edit.undo", "edit.redo", "view.icons", "view.list", "view.columns", "view.preview",
        "view.inspector", "view.onePane", "view.hidden", "pane.swap", "pane.inStep",
        "pane.add", "pane.remove", "view.jobs", "archive.create", "archive.extract", "go.search",
        "go.searchText", "terminal.toggle", "view.shelf", "shelf.add",
    ]

    private func makeToolbar() -> NSToolbar {
        let field = filterItem.searchField
        field.placeholderString = "Filter by Name"
        field.sendsSearchStringImmediately = true
        field.target = self
        field.action = #selector(filterChanged(_:))
        field.delegate = self

        let toolbar = NSToolbar(identifier: "main")
        toolbar.delegate = self
        toolbar.displayMode = .iconOnly
        toolbar.allowsUserCustomization = true
        toolbar.autosavesConfiguration = store.isKept
        return toolbar
    }

    private static func identifiers(_ ids: [String]) -> [NSToolbarItem.Identifier] {
        ids.map { NSToolbarItem.Identifier($0) }
    }

    func toolbar(
        _ toolbar: NSToolbar, itemForItemIdentifier identifier: NSToolbarItem.Identifier,
        willBeInsertedIntoToolbar flag: Bool
    ) -> NSToolbarItem? {
        if identifier == filterItem.itemIdentifier { return filterItem }
        if identifier.rawValue == "view.shelf" { return makeShelfButton() }
        if identifier.rawValue == "share" {
            let item = NSSharingServicePickerToolbarItem(itemIdentifier: identifier)
            item.delegate = self
            item.label = "Share"
            item.toolTip = "Share"
            return item
        }
        return commands[identifier.rawValue].map {
            CommandToolbarItem($0, in: commands, identifier: identifier)
        }
    }

    func toolbarDefaultItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        [.toggleSidebar, .sidebarTrackingSeparator] + Self.identifiers(["go.back", "go.forward"])
            + [.flexibleSpace] + Self.identifiers(["view.layouts"])
            + [.space] + Self.identifiers(["file.copy", "file.move", "file.newFolder"])
            + [.space] + Self.identifiers(["file.view", "share", "file.trash"])
            + [.space] + Self.identifiers(["view.shelf"])
            + [.space, filterItem.itemIdentifier]
    }

    func toolbarAllowedItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        // First the ones that most people want, then every other command that has a picture.
        let first = Self.usual + Self.more
        let others = commands.all.filter { !$0.symbol.isEmpty && !first.contains($0.id) }.map(\.id)
        return [.toggleSidebar, .sidebarTrackingSeparator] + Self.identifiers(first + ["share"] + others)
            + [filterItem.itemIdentifier, .space, .flexibleSpace]
    }
}

/// A button of the toolbar that runs a command.
@MainActor
private final class CommandToolbarItem: NSToolbarItem {
    private let command: Command
    private let commands: Commands

    init(_ command: Command, in commands: Commands, identifier: NSToolbarItem.Identifier) {
        self.command = command
        self.commands = commands
        super.init(itemIdentifier: identifier)
        label = command.title.replacingOccurrences(of: "…", with: "")
        let key = command.keys.first.map { " (\($0.symbols))" } ?? ""
        toolTip = label + key
        image = command.image
        isBordered = true
        isNavigational = command.id == "go.back" || command.id == "go.forward"
        target = self
        action = #selector(run(_:))
    }

    @objc private func run(_ sender: Any?) { commands.run(command) }

    override func validate() { isEnabled = commands.isPossible(command) }
}

extension MainWindowController: NSSharingServicePickerToolbarItemDelegate {
    func items(for pickerToolbarItem: NSSharingServicePickerToolbarItem) -> [Any] {
        table.isChoicePacked ? [] : table.chosenPaths.map { URL(fileURLWithPath: $0) }
    }
}

extension MainWindowController: NSSearchFieldDelegate {
    /// Down, Return and Escape lead back to the list, and Escape forgets the filter first.
    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        switch selector {
        case #selector(NSResponder.moveDown(_:)), #selector(NSResponder.insertNewline(_:)),
            #selector(NSResponder.insertTab(_:)):
            active.takeKeys()
        case #selector(NSResponder.cancelOperation(_:)):
            filterText = ""
            active.takeKeys()
        default:
            return false
        }
        return true
    }
}

extension MainWindowController: NSWindowDelegate {
    func windowShouldClose(_ sender: NSWindow) -> Bool { mayQuit() }

    func windowWillClose(_ notification: Notification) { end() }

    func windowDidBecomeKey(_ notification: Notification) {
        updateCut()
        // Other programs may have changed what a search had found. Folders are watched, this is not.
        panes.forEach { $0.lookAgain() }
        shelf.look()
    }
}
