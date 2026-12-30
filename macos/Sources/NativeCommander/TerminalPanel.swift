import AppKit
import CNativeCommander

/// The terminals below the panes: tabs, a search, and the buttons for the size.
@MainActor
final class TerminalPanel: NSView {
    private final class Tab {
        let view: TerminalView
        var title: String
        /// Why the shell is not there.
        var message = ""
        let age = Stopwatch()

        init(_ view: TerminalView, _ title: String) { (self.view, self.title) = (view, title) }
    }

    private let store: Store
    private let commands: Commands
    private var tabs: [Tab] = []
    private(set) var currentTab = 0

    private let strip = TabStrip()
    let searchField = NSSearchField()
    private let notFound = NSTextField(labelWithString: "Not Found")
    private let message = NSTextField(wrappingLabelWithString: "")
    private lazy var upButton = button("chevron.up", "Previous", #selector(upClicked(_:)))
    private lazy var downButton = button("chevron.down", "Next", #selector(downClicked(_:)))
    private lazy var findButton = button(
        "magnifyingglass", "Search in the Terminal (⌘F)", #selector(findClicked(_:)))
    private lazy var largeButton = button(
        "arrow.up.left.and.arrow.down.right", "Large Terminal", #selector(largeClicked(_:)))
    private lazy var hideButton = button("xmark", "Hide the Terminal", #selector(hideClicked(_:)))
    private(set) var isSearching = false
    /// What runs is asked a moment after something has changed.
    private var later: Task<Void, Never>?
    private var again: Task<Void, Never>?
    private var isActive = false { didSet { needsDisplay = true } }

    var onNew: () -> Void = {}
    var onHide: () -> Void = {}
    /// The last tab is gone.
    var onEmpty: () -> Void = {}
    var onLink: (TerminalView.Link) -> Void = { _ in }
    /// For the program of the file.
    var onFile: (String) -> Void = { _ in }
    var onKeys: (Bool) -> Void = { _ in }
    /// Something would be ended that still runs.
    var onQuestion: (_ title: String, _ detail: String, _ button: String, _ done: @escaping @MainActor () -> Void)
        -> Void = { _, _, _, _ in }

    private static let barHeight: CGFloat = 34
    private static let radius: CGFloat = 8
    /// A shell that ends sooner than this was never there for the person.
    private static let soon = 2000.0

    init(store: Store, commands: Commands) {
        self.store = store
        self.commands = commands
        super.init(frame: NSRect(x: 0, y: 0, width: 640, height: 260))
        strip.onChoose = { [weak self] in
            self?.showTab($0)
            self?.takeKeys()
        }
        strip.onClose = { [weak self] in self?.closeTab($0) }
        strip.onNew = { [weak self] in self?.onNew() }
        strip.onMove = { [weak self] in self?.moveTab($0, $1) }
        strip.onMenu = { [weak self] in self?.tabMenu($0) }
        searchField.placeholderString = "Search in the Terminal"
        searchField.sendsSearchStringImmediately = true
        searchField.controlSize = .small
        searchField.target = self
        searchField.action = #selector(searchChanged(_:))
        searchField.delegate = self
        notFound.textColor = .systemRed
        notFound.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        message.textColor = .secondaryLabelColor
        for hidden in [searchField, notFound, message, upButton, downButton] { hidden.isHidden = true }
        for view in [
            strip, searchField, notFound, message, upButton, downButton, findButton, largeButton, hideButton,
        ] { addSubview(view) }
        setAccessibilityElement(false)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    private func button(_ symbol: String, _ title: String, _ action: Selector) -> NSButton {
        let button = NSButton()
        button.image = NSImage(systemSymbolName: symbol, accessibilityDescription: title)
        button.toolTip = title
        button.setAccessibilityLabel(title)
        button.bezelStyle = .accessoryBarAction
        button.isBordered = false
        button.contentTintColor = .secondaryLabelColor
        button.refusesFirstResponder = true
        button.target = self
        button.action = action
        return button
    }

    private var choice: TerminalChoice {
        let settings = store.settings
        return TerminalChoice(
            shell: settings.terminalShell, font: settings.terminalFont, fontSize: settings.terminalFontSize,
            history: settings.terminalHistory, isOptionForPrograms: settings.terminalOption)
    }

    func applySettings() {
        for tab in tabs { tab.view.choice = choice }
        needsDisplay = true
    }

    // MARK: Tabs

    var tabCount: Int { tabs.count }
    var current: TerminalView? { tabs.indices.contains(currentTab) ? tabs[currentTab].view : nil }
    var titles: [String] { tabs.map(\.title) }

    func openTab(_ folder: String) {
        endSearch()
        let view = TerminalView(folder: folder, choice: choice)
        view.commandFor = { [weak self] in self?.commands.command(for: $0) }
        view.onChange = { [weak self] in self?.lookSoon() }
        view.onKeys = { [weak self] in self?.keysMoved($0) }
        view.onLink = { [weak self] in self?.onLink($0) }
        view.onMenu = { [weak self] in self?.menu($0) }
        view.onWish = { [weak self] in self?.grant($0) }
        let tab = Tab(view, Self.title(of: folder))
        if !view.problem.isEmpty { tab.message = "The terminal could not be started: \(view.problem)" }
        tabs.append(tab)
        // It is shown when it has its place, so that the shell begins with the right number of columns.
        view.isHidden = true
        addSubview(view)
        showTab(tabs.count - 1)
    }

    private static func title(of folder: String) -> String {
        folder.isEmpty ? "Terminal" : folder == NSHomeDirectory() ? "Home" : folder == "/" ? "/" : nameOf(folder)
    }

    func showTab(_ index: Int) {
        guard tabs.indices.contains(index) else { return }
        if index != currentTab { endSearch() }
        currentTab = index
        for (place, tab) in tabs.enumerated() { tab.view.isHidden = place != index }
        updateTabs()
        place()
        current?.resizeTerminal()
    }

    private func moveTab(_ from: Int, _ to: Int) {
        guard tabs.indices.contains(from), tabs.indices.contains(to) else { return }
        let view = current
        tabs.insert(tabs.remove(at: from), at: to)
        currentTab = tabs.firstIndex { $0.view === view } ?? 0
        updateTabs()
    }

    /// Asks first if something still runs in there.
    func closeTab(_ index: Int) {
        guard tabs.indices.contains(index) else { return }
        let view = tabs[index].view
        let state = view.state()
        guard state.isBusy else {
            removeTab(index)
            return
        }
        onQuestion(
            "“\(state.program)” Is Still Running", "Closing the terminal ends it.", "Close Terminal"
        ) { [weak self, weak view] in
            if let self, let index = tabs.firstIndex(where: { $0.view === view }) { removeTab(index) }
        }
    }

    private func closeOtherTabs(_ index: Int) {
        let kept = tabs[index].view
        for index in tabs.indices.reversed() where tabs.indices.contains(index) && tabs[index].view !== kept {
            closeTab(index)
        }
    }

    private func removeTab(_ index: Int) {
        let hadKeys = hasKeys
        if index == currentTab { endSearch() }
        let gone = tabs.remove(at: index).view
        if index < currentTab || currentTab == tabs.count { currentTab = max(0, currentTab - 1) }
        if tabs.isEmpty {
            onEmpty()
        } else {
            showTab(currentTab)
            if hadKeys { takeKeys() }
        }
        gone.end()
        gone.removeFromSuperview()
        updateTabs()
    }

    /// Before the window closes.
    func end() {
        later?.cancel()
        again?.cancel()
        tabs.forEach { $0.view.end() }
    }

    private func lookSoon() {
        guard later == nil else { return }
        later = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(150))
            guard let self, !Task.isCancelled else { return }
            later = nil
            look()
            // A program that was just started may not be there yet.
            again?.cancel()
            again = Task { [weak self] in
                try? await Task.sleep(for: .milliseconds(800))
                if !Task.isCancelled { self?.look() }
            }
        }
    }

    /// What runs and where, for the titles, and whether a shell has ended.
    private func look() {
        for tab in tabs where tab.message.isEmpty {
            let state = tab.view.state()
            if !state.hasEnded {
                tab.title = state.isBusy ? state.program : Self.title(of: state.folder)
            } else if state.exitCode != 0, tab.age.milliseconds < Self.soon {
                tab.message =
                    "The shell ended right after its start, with the number \(state.exitCode). Another one can "
                    + "be chosen in Settings, on the page Terminal."
            } else if let index = tabs.firstIndex(where: { $0 === tab }) {
                removeTab(index)
            }
        }
        updateTabs()
    }

    private func updateTabs() {
        strip.titles = titles
        strip.current = currentTab
        let text = tabs.indices.contains(currentTab) ? tabs[currentTab].message : ""
        guard text != message.stringValue else { return }
        message.stringValue = text
        message.isHidden = text.isEmpty
        place()
    }

    /// For the tests.
    var shownMessage: String { message.stringValue }

    /// Shells that wait in a folder of this disk go to another one, because they would keep it in use.
    /// True if there is one.
    func leave(disk: String, to folder: String) -> Bool {
        var isLeaving = false
        for tab in tabs {
            let there = tab.view.state().folder
            guard there == disk || inside(of: disk, there) != nil else { continue }
            isLeaving = tab.view.goTo(folder) == NC_WENT || isLeaving
        }
        return isLeaving
    }

    /// What runs in the terminals apart from the shells.
    var running: [String] {
        tabs.compactMap { tab in
            let state = tab.view.state()
            return state.isBusy ? state.program : nil
        }
    }

    // MARK: The keys

    func takeKeys() {
        if isSearching {
            window?.makeFirstResponder(searchField)
        } else if let current {
            window?.makeFirstResponder(current)
        }
    }

    var hasKeys: Bool { (window?.firstResponder as? NSView)?.isDescendant(of: self) == true }

    private func keysMoved(_ taken: Bool) {
        // From the text to the field for a search they only move inside of this panel. That is known a
        // moment later.
        guard !taken else {
            isActive = true
            onKeys(true)
            return
        }
        DispatchQueue.main.async { [weak self] in
            guard let self, isActive != hasKeys else { return }
            isActive = hasKeys
            onKeys(isActive)
        }
    }

    private func grant(_ wish: TerminalView.Wish) {
        switch wish {
        case .find: startSearch()
        case .findNext: isSearching ? search(upwards: false) : startSearch()
        case .findPrevious: isSearching ? search(upwards: true) : startSearch()
        case .newTab: onNew()
        case .closeTab: closeTab(currentTab)
        case .nextTab, .previousTab:
            showTab((currentTab + (wish == .nextTab ? 1 : tabs.count - 1)) % max(1, tabs.count))
            takeKeys()
        case .larger: setFontSize(store.settings.terminalFontSize + 1)
        case .smaller: setFontSize(store.settings.terminalFontSize - 1)
        case .usualSize: setFontSize(TerminalChoice().fontSize)
        }
    }

    private func setFontSize(_ size: Double) {
        let sizes = Settings.terminalFontSizes
        store.settings.terminalFontSize = min(max(size, sizes.lowerBound), sizes.upperBound)
    }

    // MARK: Searching

    func startSearch() {
        guard current != nil else { return }
        isSearching = true
        place()
        window?.makeFirstResponder(searchField)
        searchField.selectText(nil)
    }

    func endSearch() {
        guard isSearching else { return }
        let hadKeys = hasKeys
        isSearching = false
        notFound.isHidden = true
        current?.find("", upwards: true)
        if hadKeys { takeKeys() }
        place()
    }

    private func search(upwards: Bool) {
        guard isSearching, let current else { return }
        let text = searchField.stringValue
        let isFound = current.find(text, upwards: upwards)
        notFound.isHidden = isFound || text.isEmpty
        place()
    }

    var isNotFoundShown: Bool { !notFound.isHidden }

    @objc private func searchChanged(_ sender: Any?) { search(upwards: true) }
    @objc private func upClicked(_ sender: Any?) { search(upwards: true) }
    @objc private func downClicked(_ sender: Any?) { search(upwards: false) }
    @objc private func findClicked(_ sender: Any?) { isSearching ? endSearch() : startSearch() }
    @objc private func largeClicked(_ sender: Any?) { commands.run("terminal.large") }
    @objc private func hideClicked(_ sender: Any?) { onHide() }

    // MARK: Menus

    private func add(_ title: String, to menu: NSMenu, _ run: @escaping @MainActor () -> Void) {
        menu.addItem(ActionItem(title, run))
    }

    private func menu(_ link: TerminalView.Link) -> NSMenu? {
        guard let view = current else { return nil }
        let menu = NSMenu()
        if link.isThere {
            if link.isFile {
                add("Show “\(nameOf(link.target))” in the Pane", to: menu) { [weak self] in self?.onLink(link) }
                add("Open in Default App", to: menu) { [weak self] in self?.onFile(link.target) }
                add("Copy as Pathname", to: menu) { Clipboard.put(text: link.target) }
            } else {
                add("Open Link", to: menu) { [weak self] in self?.onLink(link) }
                add("Copy Link", to: menu) { Clipboard.put(text: link.target) }
            }
            menu.addItem(.separator())
        }
        if view.hasSelection { add("Copy", to: menu) { [weak view] in view?.copy(nil) } }
        add("Paste", to: menu) { [weak view] in view?.paste(nil) }
        add("Select All", to: menu) { [weak view] in view?.selectAll(nil) }
        add("Search…", to: menu) { [weak self] in self?.startSearch() }
        menu.addItem(.separator())
        for id in ["terminal.showFolder", "terminal.goHere"] {
            if let command = commands[id] { menu.addItem(CommandItem(command, in: commands)) }
        }
        menu.addItem(.separator())
        add("New Tab", to: menu) { [weak self] in self?.onNew() }
        add("Close Tab", to: menu) { [weak self] in self.map { $0.closeTab($0.currentTab) } }
        return menu
    }

    private func tabMenu(_ index: Int) -> NSMenu {
        let menu = NSMenu()
        add("New Tab", to: menu) { [weak self] in self?.onNew() }
        add("Close Tab", to: menu) { [weak self] in self?.closeTab(index) }
        if tabs.count > 1 { add("Close Other Tabs", to: menu) { [weak self] in self?.closeOtherTabs(index) } }
        return menu
    }

    // MARK: Places

    var isLarge = false {
        didSet {
            largeButton.contentTintColor = isLarge ? .controlAccentColor : .secondaryLabelColor
        }
    }

    func looksChanged() {
        for tab in tabs { tab.view.looksChanged() }
        strip.needsDisplay = true
        needsDisplay = true
    }

    override var isFlipped: Bool { true }

    override func setFrameSize(_ newSize: NSSize) {
        super.setFrameSize(newSize)
        place()
    }

    private func place() {
        let inner = bounds.insetBy(dx: 4, dy: 4)
        guard inner.width > 100, inner.height > 50 else { return }
        var right = inner.maxX - 4
        func put(_ view: NSView, width: CGFloat, height: CGFloat, isShown: Bool = true) {
            view.isHidden = !isShown
            guard isShown else { return }
            right -= width
            view.frame = NSRect(
                x: right, y: inner.minY + ((Self.barHeight - height) / 2).rounded(), width: width, height: height)
            right -= 4
        }
        put(hideButton, width: 24, height: 24)
        put(largeButton, width: 24, height: 24)
        put(findButton, width: 24, height: 24)
        put(downButton, width: 24, height: 24, isShown: isSearching)
        put(upButton, width: 24, height: 24, isShown: isSearching)
        put(
            searchField, width: min(200, max(80, right - inner.minX - 120)),
            height: searchField.intrinsicContentSize.height, isShown: isSearching)
        let note = notFound.intrinsicContentSize
        put(notFound, width: note.width, height: note.height, isShown: isSearching && !notFound.isHidden)
        strip.frame = NSRect(
            x: inner.minX + 4, y: inner.minY + ((Self.barHeight - TabStrip.height) / 2).rounded(),
            width: max(0, right - inner.minX - 4), height: TabStrip.height)

        var top = inner.minY + Self.barHeight
        if !message.isHidden {
            message.preferredMaxLayoutWidth = inner.width - 24
            let height = message.intrinsicContentSize.height
            message.frame = NSRect(x: inner.minX + 12, y: top, width: inner.width - 24, height: height)
            top += height + 8
        }
        let room = NSRect(x: inner.minX, y: top, width: inner.width, height: max(0, inner.maxY - top - 2))
        if let current, current.frame != room { current.frame = room }
    }

    override func draw(_ dirtyRect: NSRect) {
        let shape = NSBezierPath(
            roundedRect: bounds.insetBy(dx: 2, dy: 2), xRadius: Self.radius, yRadius: Self.radius)
        let look = Look.now
        look.console.setFill()
        shape.fill()
        if isActive, store.settings.paneStyle == .painted {
            NSGraphicsContext.saveGraphicsState()
            shape.addClip()
            look.accent.withAlphaComponent(0.22).setFill()
            NSRect(x: 0, y: 0, width: bounds.width, height: Self.barHeight + 4).fill()
            NSGraphicsContext.restoreGraphicsState()
        }
        let isOutlined = isActive && store.settings.paneStyle == .outline
        (isOutlined ? look.accent : look.line).setStroke()
        shape.lineWidth = isOutlined ? 2 : 1
        shape.stroke()
    }

    override func mouseDown(with event: NSEvent) { takeKeys() }
}

extension TerminalPanel: NSSearchFieldDelegate {
    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        switch selector {
        case #selector(NSResponder.insertNewline(_:)):
            search(upwards: !NSEvent.modifierFlags.contains(.shift))
        case #selector(NSResponder.moveUp(_:)): search(upwards: true)
        case #selector(NSResponder.moveDown(_:)): search(upwards: false)
        case #selector(NSResponder.cancelOperation(_:)): endSearch()
        default: return false
        }
        return true
    }

    func controlTextDidBeginEditing(_ notification: Notification) { keysMoved(true) }
    func controlTextDidEndEditing(_ notification: Notification) { keysMoved(false) }
}
