import AppKit
import CNativeCommander
import os

/// How terminals look and what they start.
struct TerminalChoice: Equatable {
    /// Empty for the one of the person.
    var shell = ""
    /// A family; empty for the one of the system.
    var font = ""
    var fontSize = 12.0
    var history = 10_000
    /// Option with a letter is for the program, and writes no other sign.
    var isOptionForPrograms = false
}

/// One shell and its screen. The core knows what the programs mean; this draws it and passes on what a
/// person does. The drawing is in TerminalDrawing.swift.
@MainActor
final class TerminalView: NSView {
    struct State {
        /// What runs.
        var program = ""
        var folder = ""
        /// Something else than the shell runs.
        var isBusy = false
        var hasEnded = false
        var exitCode: Int32 = 0
    }

    /// An address, or a file that exists, somewhere in the text.
    struct Link: Sendable, Equatable {
        var isFile = false
        /// The address or the path.
        var target = ""
        fileprivate(set) var first = Place(row: 0, column: 0)
        fileprivate(set) var last = Place(row: -1, column: -1)

        var isThere: Bool { !target.isEmpty }
        func covers(_ place: Place) -> Bool { isThere && place >= first && place <= last }
    }

    struct Place: Sendable, Comparable {
        var row: Int
        var column: Int

        static func < (one: Place, other: Place) -> Bool {
            (one.row, one.column) < (other.row, other.column)
        }
    }

    private struct Spot {
        let column: UInt32
        let row: UInt32
        let isRightHalf: Bool

        var place: Place { Place(row: Int(row), column: Int(column)) }
    }

    var onChange: () -> Void = {}
    var onKeys: (Bool) -> Void = { _ in }
    var onLink: (Link) -> Void = { _ in }
    /// With what is under the pointer, if it is a link.
    var onMenu: (Link) -> NSMenu? = { _ in nil }
    /// What the panel does with a key.
    enum Wish {
        case find, findNext, findPrevious, newTab, closeTab, nextTab, previousTab, larger, smaller, usualSize
    }
    var onWish: (Wish) -> Void = { _ in }
    /// The command of the window that has this key.
    var commandFor: (Key) -> Command? = { _ in nil }

    /// Why there is no shell; empty if there is one.
    private(set) var problem = ""
    var choice: TerminalChoice {
        didSet { if choice != oldValue { looksChanged() } }
    }

    private(set) var terminal: OpaquePointer?
    private var signal: (any DispatchSourceRead)?
    private var isResting = false

    /// The last screen. Its cells are a copy, to see what changes.
    private(set) var screen = NcScreen()
    private(set) var cells: [NcCell] = []
    var glyphs = TerminalGlyphs()
    private(set) var palette = NcPalette()
    private(set) var accent: RGB = 0
    private(set) var warning: RGB = 0
    private(set) var isDark = false

    /// Shows how much there is above, and scrolls as everywhere on this Mac. There is nothing in it.
    private let scroll = NSScrollView()
    private let height = LongView()
    private var isFilling = false

    private var hasKeys = false
    private(set) var isFocused = false
    private(set) var marked = ""
    /// The last key only begins a letter, such as an accent.
    private var isLetterBegun = false
    private var size = NcTerminalSize()
    private var resizeLater: Task<Void, Never>?

    private var isSelecting = false
    private var dragTimer: Timer?
    private var pointer = NSPoint.zero
    /// The program got the press of this button, so it gets the release.
    private var told: NcMouseButton?
    private var wheel: CGFloat = 0
    /// What the scroll view has got from here. It gives back what it does not need.
    private var passedOn: NSEvent?
    private(set) var link = Link()
    private var isLinkPressed = false
    /// Answers to older questions do not count.
    private var linkQuestion = 0
    private var askedAt: Place?
    private(set) var pointerShape = NSCursor.iBeam

    /// A little more often than any screen shows it.
    private static let rest = 7
    static let side: CGFloat = 8

    init(folder: String, choice: TerminalChoice) {
        self.choice = choice
        super.init(frame: NSRect(x: 0, y: 0, width: 640, height: 260))
        clipsToBounds = true
        scroll.drawsBackground = false
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = NSScroller.preferredScrollerStyle == .overlay
        scroll.verticalScrollElasticity = .none
        scroll.automaticallyAdjustsContentInsets = false
        scroll.documentView = height
        scroll.contentView.postsBoundsChangedNotifications = true
        scroll.frame = bounds
        addSubview(scroll)
        registerForDraggedTypes(Drops.types + [.string])
        setAccessibilityElement(true)
        setAccessibilityRole(.textArea)
        setAccessibilityLabel("Terminal")
        let center = NotificationCenter.default
        center.addObserver(
            self, selector: #selector(scrolled(_:)), name: NSView.boundsDidChangeNotification,
            object: scroll.contentView)
        center.addObserver(
            self, selector: #selector(systemLooksChanged(_:)),
            name: NSColor.systemColorsDidChangeNotification, object: nil)
        updateColors()
        glyphs = TerminalGlyphs(choice, scale: 2)
        start(in: folder)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    private func start(in folder: String) {
        let (folder, shell) = (Array(folder.utf8), Array(choice.shell.utf8))
        var error = NcError()
        terminal = folder.withUnsafeBufferPointer { folder in
            shell.withUnsafeBufferPointer { shell in
                var start = NcTerminalStart()
                (start.folder, start.folder_length) = (folder.baseAddress, folder.count)
                if !shell.isEmpty { (start.program, start.program_length) = (shell.baseAddress, shell.count) }
                start.size = NcTerminalSize(columns: 80, rows: 24, cell_width: 8, cell_height: 16)
                start.history = UInt32(max(0, choice.history))
                start.palette = palette
                return nc_terminal_open(&start, &error)
            }
        }
        guard let terminal else {
            problem = error.text
            return
        }
        let signal = DispatchSource.makeReadSource(
            fileDescriptor: nc_terminal_signal(terminal), queue: .main)
        signal.setEventHandler { [weak self] in
            MainActor.assumeIsolated { self?.refresh() }
        }
        self.signal = signal
        signal.activate()
    }

    /// Ends the shell and what runs in it. Nothing works after this.
    func end() {
        dragTimer?.invalidate()
        resizeLater?.cancel()
        guard let terminal, let signal else { return }
        self.terminal = nil
        self.signal = nil
        nonisolated(unsafe) let gone = terminal
        // The signal belongs to the terminal, so it has to be let go of first.
        signal.setCancelHandler { nc_terminal_free(gone) }
        signal.cancel()
        if isResting { signal.resume() }
    }

    // MARK: Looks

    override var isFlipped: Bool { true }
    override var isOpaque: Bool { true }

    private func updateColors() {
        effectiveAppearance.performAsCurrentDrawingAppearance {
            isDark = effectiveAppearance.bestMatch(from: [.aqua, .darkAqua]) == .darkAqua
            palette = TerminalColors.palette(isDark: isDark)
            accent = palette.cursor
            warning = TerminalColors.rgb(.systemOrange)
        }
    }

    private func looksChanged() {
        updateColors()
        glyphs = TerminalGlyphs(choice, scale: window?.backingScaleFactor ?? 2)
        if let terminal {
            nc_terminal_set_palette(terminal, &palette)
            resizeTerminal()
            refresh()
        }
        needsDisplay = true
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        looksChanged()
    }

    override func viewDidChangeBackingProperties() {
        super.viewDidChangeBackingProperties()
        if let scale = window?.backingScaleFactor, scale != glyphs.scale { looksChanged() }
    }

    @objc private func systemLooksChanged(_ notification: Notification) { looksChanged() }

    // MARK: Places

    override func setFrameSize(_ newSize: NSSize) {
        super.setFrameSize(newSize)
        scroll.frame = bounds
        // The first size at once, so that the first prompt is written for it.
        if cells.isEmpty {
            resizeTerminal()
            return
        }
        resizeLater?.cancel()
        resizeLater = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(30))
            if !Task.isCancelled { self?.resizeTerminal() }
        }
    }

    func resizeTerminal() {
        guard let terminal, !isHiddenOrHasHiddenAncestor else { return }
        let room = scroll.contentSize
        func fitting(_ length: CGFloat, _ cell: CGFloat) -> UInt16 {
            UInt16(min(max((length / cell).rounded(.down), 1), 2000))
        }
        let (cell, scale) = (glyphs.cell, glyphs.scale)
        let new = NcTerminalSize(
            columns: fitting(room.width - 2 * Self.side, cell.width), rows: fitting(room.height, cell.height),
            cell_width: UInt16((cell.width * scale).rounded()),
            cell_height: UInt16((cell.height * scale).rounded()))
        guard
            (new.columns, new.rows, new.cell_width, new.cell_height)
                != (size.columns, size.rows, size.cell_width, size.cell_height)
        else { return }
        size = new
        nc_terminal_resize(terminal, new)
        refresh()
    }

    var columns: Int { Int(screen.columns) }
    var rows: Int { Int(screen.rows) }

    func cellRect(_ column: Int, _ row: Int, cells: Int = 1) -> CGRect {
        let cell = glyphs.cell
        return CGRect(
            x: Self.side + CGFloat(column) * cell.width, y: CGFloat(row) * cell.height,
            width: CGFloat(cells) * cell.width, height: cell.height)
    }

    private func spot(at point: NSPoint) -> Spot {
        let x = min(max(0, (point.x - Self.side) / glyphs.cell.width), max(0, CGFloat(columns) - 0.01))
        let y = min(max(0, point.y / glyphs.cell.height), max(0, CGFloat(rows) - 0.01))
        let column = x.rounded(.down)
        return Spot(column: UInt32(column), row: UInt32(y), isRightHalf: x - column >= 0.5)
    }

    private func spot(of event: NSEvent) -> Spot { spot(at: convert(event.locationInWindow, from: nil)) }

    private func update(row: Int) {
        setNeedsDisplay(
            NSRect(
                x: 0, y: CGFloat(row) * glyphs.cell.height, width: bounds.width, height: glyphs.cell.height
            ).integral)
    }

    // MARK: What is new

    /// So that a program that writes a lot does not cost much.
    private func takeARest() {
        guard let signal, !isResting else { return }
        isResting = true
        signal.suspend()
        DispatchQueue.main.asyncAfter(deadline: .now() + .milliseconds(Self.rest)) { [weak self] in
            MainActor.assumeIsolated { self?.goOn() }
        }
    }

    private func goOn() {
        guard isResting, let signal else { return }
        isResting = false
        signal.resume()
    }

    private func refresh() {
        var new = NcScreen()
        guard let terminal, nc_terminal_screen(terminal, &new), let given = new.cells else { return }
        takeARest()
        let (columns, count) = (Int(new.columns), Int(new.columns) * Int(new.rows))
        var isNew = new.scrolled != screen.scrolled
        let hasSameShape =
            new.columns == screen.columns && new.background == screen.background && cells.count == count
        if hasSameShape {
            for row in 0..<Int(new.rows) where isDifferent(given + row * columns, row, columns) {
                update(row: row)
                isNew = true
            }
            let isCursorSame =
                new.cursor == screen.cursor && new.cursor_row == screen.cursor_row
                && new.cursor_column == screen.cursor_column && new.cursor_color == screen.cursor_color
            if !isCursorSame {
                update(row: Int(screen.cursor_row))
                update(row: Int(new.cursor_row))
                inputContext?.invalidateCharacterCoordinates()
            }
            cells.withUnsafeMutableBufferPointer { old in
                if let place = old.baseAddress { place.update(from: given, count: count) }
            }
        } else {
            isNew = true
            needsDisplay = true
            cells = Array(UnsafeBufferPointer(start: given, count: count))
        }
        screen = new
        screen.cells = nil
        showHeight()
        // What is under the pointer may be something else now.
        if isNew { dropLink() }

        let copied = Self.text(nc_terminal_take_copied(terminal))
        if !copied.isEmpty { Clipboard.put(text: copied) }
        onChange()
    }

    private func isDifferent(_ given: UnsafePointer<NcCell>, _ row: Int, _ columns: Int) -> Bool {
        let isSame = cells.withUnsafeBufferPointer { old in
            old.baseAddress.map {
                memcmp(given, $0 + row * columns, columns * MemoryLayout<NcCell>.stride) == 0
            } ?? false
        }
        // The other parts of a joined character are not in the cell.
        return !isSame
            || UnsafeBufferPointer(start: given, count: columns).contains { $0.has(NC_CELL_JOINED) }
    }

    /// The length of the scroller, and where it is.
    private func showHeight() {
        isFilling = true
        defer { isFilling = false }
        let line = glyphs.cell.height
        let room = scroll.contentSize
        let wanted = NSSize(width: room.width, height: CGFloat(screen.history) * line + room.height)
        if height.frame.size != wanted { height.setFrameSize(wanted) }
        let above = CGFloat(screen.history) - CGFloat(screen.scrolled)
        // A slow finger moves less than a line at once, and that must not be taken back.
        if (scroll.contentView.bounds.minY / line).rounded() != above {
            scroll.contentView.scroll(to: NSPoint(x: 0, y: above * line))
            scroll.reflectScrolledClipView(scroll.contentView)
        }
    }

    @objc private func scrolled(_ notification: Notification) {
        guard let terminal, !isFilling else { return }
        let above = (scroll.contentView.bounds.minY / glyphs.cell.height).rounded()
        let wanted = UInt32(min(max(0, CGFloat(screen.history) - above), CGFloat(screen.history)))
        guard wanted != screen.scrolled else { return }
        nc_terminal_scroll_to(terminal, wanted)
        refresh()
    }

    /// Asks the system, so not for every picture.
    func state() -> State {
        var status = NcTerminalStatus()
        guard let terminal, nc_terminal_status(terminal, &status) else {
            return State(hasEnded: true, exitCode: -1)
        }
        func text(_ bytes: UnsafePointer<UInt8>?, _ length: Int) -> String {
            String(decoding: UnsafeBufferPointer(start: bytes, count: bytes == nil ? 0 : length), as: UTF8.self)
        }
        return State(
            program: text(status.program, status.program_length),
            folder: text(status.folder, status.folder_length), isBusy: status.is_busy,
            hasEnded: status.has_ended, exitCode: status.exit_code)
    }

    fileprivate nonisolated static func text(_ bytes: NcBytes) -> String {
        defer { nc_bytes_free(bytes) }
        guard let data = bytes.data else { return "" }
        return String(decoding: UnsafeBufferPointer(start: data, count: bytes.length), as: UTF8.self)
    }

    /// All characters of a cell that has more than one.
    func joinedText(_ column: Int, _ row: Int) -> String {
        terminal.map { Self.text(nc_terminal_joined($0, UInt32(column), UInt32(row))) } ?? ""
    }

    /// What can be seen, line by line.
    var text: String {
        guard columns > 0 else { return "" }
        return stride(from: 0, to: cells.count, by: columns).map { start in
            var line = ""
            for cell in cells[start..<start + columns] {
                line.unicodeScalars.append(Unicode.Scalar(cell.text == 0 ? 0x20 : cell.text) ?? " ")
            }
            while line.hasSuffix(" ") { line.removeLast() }
            return line
        }.joined(separator: "\n")
    }

    override func accessibilityValue() -> Any? { text }

    // MARK: Commands

    @discardableResult
    func insertPaths(_ paths: [String]) -> Bool {
        let all = Array(paths.joined(separator: "\0").utf8)
        return terminal.map { nc_terminal_insert_paths($0, all, all.count) } ?? false
    }

    func goTo(_ folder: String) -> NcWent {
        guard let terminal else { return NC_WENT }
        let bytes = Array(folder.utf8)
        return NcWent(rawValue: UInt32(nc_terminal_go_to(terminal, bytes, bytes.count)))
    }

    var hasSelection: Bool { cells.contains { $0.has(NC_CELL_SELECTED) } }

    @objc func copy(_ sender: Any?) {
        let text = terminal.map { Self.text(nc_terminal_selected($0)) } ?? ""
        if !text.isEmpty { Clipboard.put(text: text) }
    }

    @objc func paste(_ sender: Any?) {
        let paths = Clipboard.paths
        if Clipboard.hasPacked {
            // A shell cannot find what is in an archive.
            NSSound.beep()
        } else if !paths.isEmpty {
            // Files that were copied in a list are wanted as paths.
            insertPaths(paths)
        } else if let text = NSPasteboard.general.string(forType: .string) {
            paste(text: text)
        }
    }

    private func paste(text: String) {
        let bytes = Array(text.utf8)
        if let terminal { nc_terminal_paste(terminal, bytes, bytes.count) }
    }

    override func selectAll(_ sender: Any?) {
        if let terminal { nc_terminal_select_all(terminal) }
    }

    /// The next place with this text; false if it is nowhere. An empty text ends the search.
    @discardableResult
    func find(_ text: String, upwards: Bool) -> Bool {
        guard let terminal else { return false }
        let bytes = Array(text.utf8)
        let isFound = nc_terminal_find(terminal, bytes, bytes.count, upwards)
        refresh()
        return isFound
    }

    // MARK: Keys

    /// Keys that write no letter.
    private static let plainKeys: [String: NcKey] = [
        "return": NC_KEY_ENTER, "enter": NC_KEY_ENTER, "tab": NC_KEY_TAB, "delete": NC_KEY_BACKSPACE,
        "escape": NC_KEY_ESCAPE, "up": NC_KEY_UP, "down": NC_KEY_DOWN, "right": NC_KEY_RIGHT,
        "left": NC_KEY_LEFT, "home": NC_KEY_HOME, "end": NC_KEY_END, "pageup": NC_KEY_PAGE_UP,
        "pagedown": NC_KEY_PAGE_DOWN, "insert": NC_KEY_INSERT, "forwarddelete": NC_KEY_DELETE,
    ]

    private static func number(of name: String) -> UInt8? {
        if let key = plainKeys[name] { return UInt8(key.rawValue) }
        guard name.count > 1, name.hasPrefix("f"), let number = UInt8(name.dropFirst()) else { return nil }
        return UInt8(NC_KEY_F.rawValue) + number
    }

    private static func held(_ flags: NSEvent.ModifierFlags) -> UInt8 {
        UInt8(
            (flags.contains(.shift) ? NC_HELD_SHIFT : 0) | (flags.contains(.option) ? NC_HELD_ALT : 0)
                | (flags.contains(.control) ? NC_HELD_CTRL : 0))
    }

    private func send(_ text: String, held: UInt8 = 0) {
        let bytes = Array(text.utf8)
        if let terminal, !bytes.isEmpty { nc_terminal_type(terminal, bytes, bytes.count, held) }
    }

    /// Keys that do something here and not in the program. Programs never get to know of Command.
    private func runOwnKey(_ key: Key) -> Bool {
        let page = Int32(max(1, rows - 1))
        let all = Int32(clamping: screen.history)
        let control = UInt8(NC_HELD_CTRL)
        func scroll(_ lines: Int32) { if let terminal { nc_terminal_scroll(terminal, lines) } }
        switch key.text {
        case "cmd+f": onWish(.find)
        case "cmd+g": onWish(.findNext)
        case "shift+cmd+g": onWish(.findPrevious)
        case "cmd+t": onWish(.newTab)
        case "cmd+w": onWish(.closeTab)
        case "ctrl+tab", "shift+cmd+]": onWish(.nextTab)
        case "ctrl+shift+tab", "shift+cmd+[": onWish(.previousTab)
        case "cmd++", "cmd+=", "shift+cmd+=": onWish(.larger)
        case "cmd+-": onWish(.smaller)
        case "cmd+0": onWish(.usualSize)
        // What every shell understands under these keys.
        case "cmd+k": send("l", held: control)
        case "cmd+left": send("a", held: control)
        case "cmd+right": send("e", held: control)
        case "cmd+delete": send("u", held: control)
        case "cmd+up": scroll(1)
        case "cmd+down": scroll(-1)
        case "shift+pageup", "cmd+pageup": scroll(page)
        case "shift+pagedown", "cmd+pagedown": scroll(-page)
        case "shift+home", "cmd+home": scroll(all)
        case "shift+end", "cmd+end": scroll(-all)
        default: return false
        }
        return true
    }

    /// Everything goes to the program, except what is pressed with Command, and the keys for this panel.
    /// The window and the menu bar have other plans for many of them, so this comes first.
    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        guard hasKeys, let key = Key(event) else { return false }
        if runOwnKey(key) { return true }
        let command = commandFor(key)
        if key.modifiers.contains(.command) {
            // Whoever is in the terminal does not mean the files that are selected somewhere else.
            guard let command, ["File", "Edit", "Select"].contains(command.group) else { return false }
            // Copy, Paste and Select All are for the text as well.
            return command.selector.map { !responds(to: $0) } ?? true
        }
        if command?.group == "Terminal" { return false }
        keyDown(with: event)
        return true
    }

    override func keyDown(with event: NSEvent) {
        guard let terminal else { return }
        if let key = Key(event), runOwnKey(key) { return }
        let flags = event.modifierFlags
        guard !flags.contains(.command) else {
            super.keyDown(with: event)
            return
        }
        let held = Self.held(flags)
        let isComposing = !marked.isEmpty || isLetterBegun
        if !isComposing {
            if let key = Key(event), let number = Self.number(of: key.name) {
                if let word = Self.steps[key.text] {
                    send(word, held: UInt8(NC_HELD_ALT))
                } else {
                    nc_terminal_press(terminal, number, held)
                }
                return
            }
            if flags.contains(.control) || (flags.contains(.option) && choice.isOptionForPrograms) {
                // The letter on the key, also with another alphabet: Ctrl+C is Ctrl+С.
                let letter = event.characters(byApplyingModifiers: .command)?.lowercased() ?? ""
                if letter.unicodeScalars.first.map({ $0.isASCII && $0.value >= 0x20 }) == true {
                    send(letter, held: held)
                }
                return
            }
            // A keyboard that only knows letters needs no help. This also keeps a held key repeating, where
            // other programs offer accents.
            let isPlain = inputContext?.selectedKeyboardInputSource?.contains("keylayout") != false
            if isPlain, let typed = event.characters, let first = typed.unicodeScalars.first,
                first.value >= 0x20, first.value != 0x7f, !(0xF700...0xF8FF).contains(first.value)
            {
                send(typed)
                return
            }
        }
        isLetterBegun = !isLetterBegun && event.characters?.isEmpty == true
        interpretKeyEvents([event])
    }

    /// Option with an arrow goes from word to word, as everywhere on the Mac.
    private static let steps = ["opt+left": "b", "opt+right": "f"]

    override func doCommand(by selector: Selector) {}

    override var acceptsFirstResponder: Bool { true }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { false }

    override func becomeFirstResponder() -> Bool {
        hasKeys = true
        updateFocus()
        onKeys(true)
        return true
    }

    override func resignFirstResponder() -> Bool {
        hasKeys = false
        if !marked.isEmpty {
            marked = ""
            inputContext?.discardMarkedText()
        }
        dropLink()
        updateFocus()
        onKeys(false)
        return true
    }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        let center = NotificationCenter.default
        for name in [NSWindow.didBecomeKeyNotification, NSWindow.didResignKeyNotification] {
            center.removeObserver(self, name: name, object: nil)
            if let window {
                center.addObserver(self, selector: #selector(keyWindowChanged(_:)), name: name, object: window)
            }
        }
        if window != nil { looksChanged() }
    }

    @objc private func keyWindowChanged(_ notification: Notification) { updateFocus() }

    private func updateFocus() {
        let isNow = hasKeys && window?.isKeyWindow == true
        guard isNow != isFocused else { return }
        isFocused = isNow
        if let terminal { nc_terminal_set_focused(terminal, isNow) }
        update(row: Int(screen.cursor_row))
    }

    // MARK: The mouse

    private func tell(_ act: NcMouseAct, _ button: NcMouseButton, _ event: NSEvent) -> Bool {
        guard let terminal else { return false }
        let at = spot(of: event)
        return nc_terminal_mouse(
            terminal, UInt8(act.rawValue), UInt8(button.rawValue), at.column, at.row,
            Self.held(event.modifierFlags))
    }

    /// Whether the program takes this press. With Shift a person can always select.
    private func tellPress(_ button: NcMouseButton, _ event: NSEvent) -> Bool {
        guard screen.wants_mouse, !event.modifierFlags.contains(.shift), tell(NC_MOUSE_PRESS, button, event)
        else { return false }
        told = button
        return true
    }

    private func tellRelease(_ event: NSEvent) -> Bool {
        guard let button = told else { return false }
        told = nil
        _ = tell(NC_MOUSE_RELEASE, button, event)
        return true
    }

    override func mouseDown(with event: NSEvent) {
        window?.makeFirstResponder(self)
        guard let terminal else { return }
        let flags = event.modifierFlags.intersection([.shift, .option, .control, .command])
        let at = spot(of: event)
        if flags == .control, !screen.wants_mouse, let menu = menu(for: event) {
            NSMenu.popUpContextMenu(menu, with: event, for: self)
            return
        }
        if flags == .command {
            if link.covers(at.place) {
                isLinkPressed = true
                return
            }
            // The click was faster than the answer. A program that wants the mouse is not kept waiting for it.
            if !screen.wants_mouse, askForLink(at, { [weak self] in self?.onLink($0) }) { return }
        }
        if tellPress(NC_BUTTON_LEFT, event) { return }
        let clicks = (max(1, event.clickCount) - 1) % 3 + 1
        if flags.contains(.shift), hasSelection, clicks == 1 {
            nc_terminal_extend_selection(terminal, at.column, at.row, at.isRightHalf)
        } else {
            let grab =
                flags.contains(.option)
                ? NC_GRAB_BLOCK : [NC_GRAB_LETTERS, NC_GRAB_WORDS, NC_GRAB_LINES][clicks - 1]
            nc_terminal_select(terminal, UInt8(grab.rawValue), at.column, at.row, at.isRightHalf)
        }
        isSelecting = true
    }

    override func mouseDragged(with event: NSEvent) {
        if let button = told {
            _ = tell(NC_MOUSE_MOVE, button, event)
            return
        }
        guard isSelecting else { return }
        pointer = convert(event.locationInWindow, from: nil)
        let isOutside = pointer.y < 0 || pointer.y >= bounds.height
        if isOutside, dragTimer == nil {
            dragTimer = Timer.scheduledTimer(withTimeInterval: 0.04, repeats: true) { [weak self] _ in
                MainActor.assumeIsolated { self?.dragSelection() }
            }
        } else if !isOutside {
            stopDragging()
        }
        dragSelection()
    }

    private func stopDragging() {
        dragTimer?.invalidate()
        dragTimer = nil
    }

    private func dragSelection() {
        guard let terminal else { return }
        if dragTimer != nil {
            // The further away, the faster.
            let beyond = pointer.y < 0 ? -pointer.y : pointer.y - bounds.height
            let lines = 1 + Int32(max(0, beyond) / (2 * glyphs.cell.height))
            nc_terminal_scroll(terminal, pointer.y < 0 ? lines : -lines)
        }
        let at = spot(at: pointer)
        nc_terminal_extend_selection(terminal, at.column, at.row, at.isRightHalf)
    }

    override func mouseUp(with event: NSEvent) {
        if isLinkPressed {
            isLinkPressed = false
            let pressed = link
            dropLink()
            if pressed.covers(spot(of: event).place) { onLink(pressed) }
            return
        }
        if tellRelease(event) { return }
        isSelecting = false
        stopDragging()
    }

    override func rightMouseDown(with event: NSEvent) {
        window?.makeFirstResponder(self)
        if !tellPress(NC_BUTTON_RIGHT, event) { super.rightMouseDown(with: event) }
    }

    override func rightMouseDragged(with event: NSEvent) { mouseDragged(with: event) }

    override func rightMouseUp(with event: NSEvent) {
        if !tellRelease(event) { super.rightMouseUp(with: event) }
    }

    override func otherMouseDown(with event: NSEvent) {
        window?.makeFirstResponder(self)
        if event.buttonNumber == 2 { _ = tellPress(NC_BUTTON_MIDDLE, event) }
    }

    override func otherMouseDragged(with event: NSEvent) { mouseDragged(with: event) }
    override func otherMouseUp(with event: NSEvent) { _ = tellRelease(event) }

    override func scrollWheel(with event: NSEvent) {
        if event === passedOn { return }
        if screen.history > 0, !screen.wants_mouse {
            passedOn = event
            scroll.scrollWheel(with: event)
            return
        }
        // A trackpad tells the way in points, a wheel in notches, which are three lines.
        wheel +=
            event.hasPreciseScrollingDeltas
            ? event.scrollingDeltaY / glyphs.cell.height : event.scrollingDeltaY * 3
        let lines = wheel.rounded(.towardZero)
        guard let terminal, lines != 0 else { return }
        wheel -= lines
        let at = spot(of: event)
        nc_terminal_wheel(
            terminal, Int32(min(max(lines, -1000), 1000)), at.column, at.row, Self.held(event.modifierFlags))
    }

    /// The scroller takes its clicks, and everything else is for the text.
    override func hitTest(_ point: NSPoint) -> NSView? {
        let hit = super.hitTest(point)
        return hit is NSScroller || hit == nil ? hit : self
    }

    override func menu(for event: NSEvent) -> NSMenu? {
        window?.makeFirstResponder(self)
        // The menu comes at once, or without the link if a slow disk has to be asked for it.
        return onMenu(linkSoon(at: spot(of: event)))
    }

    // MARK: Links

    /// Finds out on another thread what is at a place of the screen. False if there cannot be a link; then
    /// `found` is never called.
    @discardableResult
    private func askForLink(_ at: Spot, _ found: @escaping @MainActor (Link) -> Void) -> Bool {
        guard let terminal, let guess = nc_terminal_guess_link(terminal, at.column, at.row) else { return false }
        nonisolated(unsafe) let taken = guess
        Task { found(await Paths.inBackground { Link(nc_link_guess_check(taken)) }) }
        return true
    }

    private func linkSoon(at: Spot) -> Link {
        guard let terminal, let guess = nc_terminal_guess_link(terminal, at.column, at.row) else { return Link() }
        nonisolated(unsafe) let taken = guess
        let answer = OSAllocatedUnfairLock(initialState: Link())
        let isThere = DispatchSemaphore(value: 0)
        DispatchQueue.global(qos: .userInitiated).async {
            let link = Link(nc_link_guess_check(taken))
            answer.withLock { $0 = link }
            isThere.signal()
        }
        _ = isThere.wait(timeout: .now() + .milliseconds(120))
        return answer.withLock { $0 }
    }

    /// Shows a link under the pointer while Command is held.
    private func lookForLink(at point: NSPoint) {
        let at = spot(at: point)
        if at.place == askedAt || link.covers(at.place) { return }
        dropLink()
        askedAt = at.place
        askForLink(at) { [weak self, question = linkQuestion] link in
            // Meanwhile the pointer or the text may have moved on.
            if let self, question == linkQuestion { show(link) }
        }
    }

    private func show(_ link: Link) {
        guard link.isThere else { return }
        self.link = link
        show(NSCursor.pointingHand)
        for row in link.first.row...link.last.row { update(row: row) }
        // A program can write anything over an address of its own.
        if !link.isFile { toolTip = link.target }
    }

    private func dropLink() {
        linkQuestion += 1
        askedAt = nil
        show(screen.wants_mouse ? NSCursor.arrow : NSCursor.iBeam)
        guard link.isThere else { return }
        for row in link.first.row...link.last.row { update(row: row) }
        link = Link()
        toolTip = nil
    }

    private func show(_ cursor: NSCursor) {
        guard cursor !== pointerShape else { return }
        pointerShape = cursor
        window?.invalidateCursorRects(for: self)
    }

    override func resetCursorRects() { addCursorRect(visibleRect, cursor: pointerShape) }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(
            NSTrackingArea(
                rect: .zero,
                options: [.mouseMoved, .mouseEnteredAndExited, .activeInKeyWindow, .inVisibleRect],
                owner: self))
    }

    override func mouseMoved(with event: NSEvent) {
        if event.modifierFlags.intersection([.shift, .option, .control, .command]) == .command {
            lookForLink(at: convert(event.locationInWindow, from: nil))
        } else {
            dropLink()
        }
        if screen.wants_mouse, !event.modifierFlags.contains(.shift) {
            _ = tell(NC_MOUSE_MOVE, NC_BUTTON_NONE, event)
        }
    }

    override func mouseExited(with event: NSEvent) { dropLink() }

    override func flagsChanged(with event: NSEvent) {
        super.flagsChanged(with: event)
        guard event.modifierFlags.contains(.command) else {
            dropLink()
            return
        }
        guard let window else { return }
        let point = convert(window.mouseLocationOutsideOfEventStream, from: nil)
        if bounds.contains(point) { lookForLink(at: point) }
    }

    // MARK: Files that are dropped

    override func draggingEntered(_ sender: any NSDraggingInfo) -> NSDragOperation {
        // A shell cannot find what is in an archive.
        FilesOutside.arePacked(on: sender.draggingPasteboard) ? [] : .copy
    }

    override func performDragOperation(_ sender: any NSDraggingInfo) -> Bool {
        drop(sender.draggingPasteboard)
    }

    func drop(_ board: NSPasteboard) -> Bool {
        let paths = FilesOutside.paths(on: board)
        guard !FilesOutside.arePacked(on: board) else { return false }
        if !paths.isEmpty {
            guard insertPaths(paths) else { return false }
        } else if let text = board.string(forType: .string) {
            paste(text: text)
        } else {
            return false
        }
        window?.makeFirstResponder(self)
        return true
    }
}

/// Something as high as all lines together, for the scroller. The first line is at the top.
private final class LongView: NSView {
    override var isFlipped: Bool { true }
}

extension TerminalView.Link {
    /// Takes what the core has found out.
    fileprivate init(_ given: NcLink) {
        self.init(isFile: given.kind == UInt8(NC_LINK_FILE.rawValue), target: TerminalView.text(given.target))
        first = .init(row: Int(given.first_row), column: Int(given.first_column))
        last = .init(row: Int(given.last_row), column: Int(given.last_column))
    }
}

extension NcCell {
    func has(_ flag: Int) -> Bool { flags & UInt32(flag) != 0 }
}

extension TerminalView: NSMenuItemValidation {
    func validateMenuItem(_ item: NSMenuItem) -> Bool {
        switch item.action {
        case #selector(TerminalView.copy(_:)): hasSelection
        case #selector(TerminalView.paste(_:)):
            Clipboard.hasFiles || NSPasteboard.general.availableType(from: [.string]) != nil
        default: true
        }
    }
}

/// For keyboards that need several keys for a letter.
extension TerminalView: @preconcurrency NSTextInputClient {
    func insertText(_ string: Any, replacementRange: NSRange) {
        setMarked("")
        send((string as? NSAttributedString)?.string ?? string as? String ?? "")
    }

    func setMarkedText(_ string: Any, selectedRange: NSRange, replacementRange: NSRange) {
        setMarked((string as? NSAttributedString)?.string ?? string as? String ?? "")
    }

    private func setMarked(_ text: String) {
        guard text != marked else { return }
        marked = text
        update(row: Int(screen.cursor_row))
    }

    func unmarkText() { setMarked("") }

    func hasMarkedText() -> Bool { !marked.isEmpty }

    func markedRange() -> NSRange {
        marked.isEmpty ? NSRange(location: NSNotFound, length: 0) : NSRange(location: 0, length: marked.utf16.count)
    }

    func selectedRange() -> NSRange { NSRange(location: marked.utf16.count, length: 0) }

    func validAttributesForMarkedText() -> [NSAttributedString.Key] { [] }

    func attributedSubstring(forProposedRange range: NSRange, actualRange: NSRangePointer?) -> NSAttributedString? {
        nil
    }

    func characterIndex(for point: NSPoint) -> Int { NSNotFound }

    func firstRect(forCharacterRange range: NSRange, actualRange: NSRangePointer?) -> NSRect {
        let place = cellRect(Int(screen.cursor_column), Int(screen.cursor_row))
        return window?.convertToScreen(convert(place, to: nil)) ?? .zero
    }
}
