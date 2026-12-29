import AppKit
import SwiftUI

/// The window: the sidebar, two panes, the toolbar, and what belongs to all of them. The commands are in
/// WindowCommands.swift, and what happens to files is in WindowFiles.swift.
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
    private(set) var panes: [Pane]
    private(set) var activeIndex = 0
    let panesView: PanesView
    let splitController = NSSplitViewController()
    var settingsWindow: SettingsWindow?
    var palette: Palette?
    var sheet: CopyModel?
    /// Plans without a window, until everything about them is known.
    var quiet: [CopyModel] = []
    var mayQuitNow = false
    private var isStarted = false

    /// Called when a folder was read in the active pane, with a message if that failed.
    var onOpened: (String?) -> Void = { _ in }

    let filterItem = NSSearchToolbarItem(itemIdentifier: .init("filter"))

    var active: Pane { panes[activeIndex] }
    var other: Pane { panes[1 - activeIndex] }
    var table: FileTable { active.table }
    var readMilliseconds: Double { active.readMilliseconds }
    var isOnePane: Bool { panesView.alone != nil }

    init(store: Store) {
        self.store = store
        operations = Operations(folder: store.folder)
        sidebar = Sidebar(store: store)
        visits = Visits(file: joined(store.folder, "visits"))
        bar = JobBarModel(operations)
        panes = [Pane(icons: icons), Pane(icons: icons)]
        let barHolder = NSView(frame: NSRect(x: 0, y: 0, width: 600, height: JobBar.height))
        panesView = PanesView(panes: panes.map(\.view), bar: barHolder)

        let window = MainWindow(
            contentRect: NSRect(x: 0, y: 0, width: 1200, height: 760),
            styleMask: [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView],
            backing: .buffered, defer: false)
        super.init(window: window)
        fill(barHolder)
        fill(window)
        connect()
        addCommands()
        window.commands = commands
        applySettings()
        observeFiles()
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
        splitController.splitView.autosaveName = store.isKept ? "sidebar" : nil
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
            undo: { [weak self] in self?.operations.undo() })
        let view = NSHostingView(rootView: JobBar(model: bar, actions: actions))
        // Its size comes from the window and not the other way round.
        view.sizingOptions = []
        view.frame = holder.bounds
        view.autoresizingMask = [.width, .height]
        holder.addSubview(view)
    }

    private func connect() {
        for pane in panes {
            pane.table.commands = commands
            pane.onActivate = { [weak self, weak pane] in
                guard let self, let pane, pane !== active else { return }
                activate(panes.firstIndex { $0 === pane } ?? 0, takeKeys: false)
            }
            pane.onOpened = { [weak self, weak pane] error in
                guard let self, let pane else { return }
                if error == nil { remember(pane.folder) }
                updateExpected()
                if pane === active { onOpened(error) }
            }
            pane.onFolderChange = { [weak self] in self?.updateFolder() }
            pane.onOpenFile = { [weak self] in self?.openFile($0) }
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
        icons.onArrival = { [weak self] in
            self?.panes.forEach { $0.table.refreshRows() }
            self?.showFolderInTitle()
        }
        sidebar.onOpen = { [weak self] in self?.active.open($0) }
        sidebar.onDrop = { [weak self] in self?.dropped($0, on: $1, moving: $2) }
        sidebar.onKeysReturned = { [weak self] in self?.active.takeKeys() }
        sidebar.onMenu = { [weak self] in self?.placeMenu($0) }
        sidebar.onProblem = { [weak self] in self?.showProblem($0, $1) }
        panesView.onMove = { [weak self] in self?.saveState() }
        operations.onChange = { [weak self] in self?.operationsChanged() }
        operations.onFinish = { [weak self] in self?.jobFinished($0) }
        bar.onChange = { [weak self] in self?.updateBar() }
        store.onSettingsChange = { [weak self] in self?.applySettings(before: $0) }
    }

    /// Shows what was open last time, or these folders.
    func start(folders: [String] = []) {
        let before = store.settings.restoreTabs ? store.state.panes : []
        for (index, pane) in panes.enumerated() {
            let kept = store.state.panes.indices.contains(index) ? store.state.panes[index] : .init()
            var state = before.indices.contains(index) ? before[index] : .init()
            (state.hiddenColumns, state.widths) = (kept.hiddenColumns, kept.widths)
            let folder = folders.indices.contains(index) ? fullPath(folders[index]) : nil
            pane.restore(state, folder: folder)
        }
        panesView.share = min(max(0.1, store.state.split), 0.9)
        activate(folders.isEmpty ? min(max(0, store.state.active), 1) : 0)
        if store.state.onePane { panesView.alone = activeIndex }
        isStarted = true
    }

    private func fullPath(_ path: String) -> String {
        typedPath(path, from: FileManager.default.currentDirectoryPath)
    }

    /// Reads the folder in the background and shows it when it is there.
    func openFolder(_ path: String) { active.open(fullPath(path)) }

    // MARK: The panes

    func activate(_ index: Int, takeKeys: Bool = true) {
        activeIndex = index
        for (place, pane) in panes.enumerated() { pane.view.isActive = place == index }
        if isOnePane, panesView.alone != index { panesView.alone = index }
        if takeKeys { active.takeKeys() }
        updateFolder()
        selectionChanged()
    }

    func showOnePane(_ one: Bool) {
        panesView.alone = one ? activeIndex : nil
        saveState()
    }

    func swapPanes() {
        panes.reverse()
        activeIndex = 1 - activeIndex
        panesView.swap()
        active.takeKeys()
        saveState()
    }

    private func updateFolder() {
        guard let window else { return }
        window.title = Pane.title(of: active.folder)
        window.subtitle = active.folder == "/" ? "" : shortPath(parentOf(active.folder))
        showFolderInTitle()
        sidebar.show(active.folder)
    }

    /// The title bar draws the icon of the folder, so it has to wait for the icon service too.
    private func showFolderInTitle() {
        let url = URL(fileURLWithPath: active.folder, isDirectory: true)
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

    private func saveState() {
        guard isStarted else { return }
        store.state.panes = panes.map(\.state)
        store.state.active = activeIndex
        store.state.onePane = isOnePane
        store.state.split = panesView.share
        store.save()
    }

    /// Before the program ends, by the window or by the menu.
    func end() {
        guard isStarted else { return }
        saveState()
        isStarted = false
        store.saveNow()
        if store.isKept { visits.save() }
        panes.forEach { $0.stopWatching() }
        operations.close()
    }

    func applySettings(before: Settings? = nil) {
        let settings = store.settings
        for pane in panes {
            pane.table.showHidden(settings.hiddenShown)
            pane.table.use(textSize: settings.textSize, striped: settings.striped)
            pane.isTabStripAlways = settings.tabStripAlways
            pane.view.style = settings.paneStyle
        }
        NSApplication.shared.appearance =
            switch settings.mode {
            case .auto: nil
            case .light: NSAppearance(named: .aqua)
            case .dark: NSAppearance(named: .darkAqua)
            }
        if before?.favorites != settings.favorites || before?.recentShown != settings.recentShown {
            sidebar.rebuild()
        }
        if before?.keys != settings.keys {
            commands.use(settings.keys)
            NSApplication.shared.mainMenu = MainMenu.make(appName: Self.appName, commands: commands)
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
        if key.text == "return", store.settings.returnKey == .renames {
            commands.run("file.rename")
            return true
        }
        guard let command = commands.command(for: key) else { return false }
        if !commands.run(command) { NSSound.beep() }
        return true
    }
}

// MARK: - The toolbar

extension MainWindowController: NSToolbarDelegate {
    private static let usual = [
        "go.back", "go.forward", "file.copy", "file.move", "file.newFolder", "file.view", "file.trash",
    ]
    private static let more = [
        "go.up", "go.home", "go.refresh", "go.folder", "file.newFile", "file.rename", "file.edit",
        "file.info", "edit.undo", "edit.redo", "view.onePane", "view.hidden", "pane.swap", "view.jobs",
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
            + [.flexibleSpace] + Self.identifiers(["file.copy", "file.move", "file.newFolder"])
            + [.space] + Self.identifiers(["file.view", "share", "file.trash"])
            + [.space, filterItem.itemIdentifier]
    }

    func toolbarAllowedItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        [.toggleSidebar, .sidebarTrackingSeparator] + Self.identifiers(Self.usual + Self.more + ["share"])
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
        table.chosenPaths.map { URL(fileURLWithPath: $0) }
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

    func windowDidBecomeKey(_ notification: Notification) { updateCut() }
}
