import AppKit

/// The Drop Zone beside the panes: its files, and above and below them what can be done with all of them.
@MainActor
final class ShelfPanel: NSView {
    private let shelf: Shelf
    let files: ShelfView
    private let title = NSTextField(labelWithString: "Drop Zone")
    private let count = NSTextField(labelWithString: "")
    private lazy var sectionButton = button("plus", "New Section", #selector(sectionClicked(_:)))
    private lazy var moreButton = button("ellipsis.circle", "More", #selector(moreClicked(_:)))
    private lazy var hideButton = button("xmark", "Hide the Drop Zone", #selector(hideClicked(_:)))
    private lazy var copyButton = wide("Copy to…", #selector(copyClicked(_:)))
    private lazy var moveButton = wide("Move to…", #selector(moveClicked(_:)))
    private let line = NSBox()

    var onNewSection: () -> Void = {}
    var onHide: () -> Void = {}
    var onMenu: () -> NSMenu? = { nil }
    /// The folders into which the files can go.
    var onWhereTo: (_ moving: Bool) -> NSMenu? = { _ in nil }

    private static let barHeight: CGFloat = 34
    private static let footHeight: CGFloat = 44

    init(shelf: Shelf, icons: FileIcons) {
        self.shelf = shelf
        files = ShelfView(shelf: shelf, icons: icons)
        super.init(frame: NSRect(x: 0, y: 0, width: 260, height: 500))
        title.font = .boldSystemFont(ofSize: NSFont.systemFontSize)
        count.font = .monospacedDigitSystemFont(ofSize: NSFont.smallSystemFontSize, weight: .regular)
        count.textColor = .secondaryLabelColor
        line.boxType = .separator
        let all: [NSView] = [
            title, count, sectionButton, moreButton, hideButton, files, line, copyButton, moveButton,
        ]
        for view in all { addSubview(view) }
        update()
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    override var isFlipped: Bool { true }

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

    private func wide(_ title: String, _ action: Selector) -> NSButton {
        let button = NSButton(title: title, target: self, action: action)
        button.refusesFirstResponder = true
        return button
    }

    func update() {
        files.rebuild()
        let number = shelf.count
        count.stringValue = number == 0 ? "" : Texts.count(number)
        sectionButton.isEnabled = shelf.sections.count < Shelf.mostSections
        for view in [line, copyButton, moveButton] { view.isHidden = number == 0 }
        needsLayout = true
    }

    override func draw(_ dirtyRect: NSRect) {
        guard let side = Look.now.side else { return }
        side.setFill()
        dirtyRect.fill()
    }

    override func layout() {
        super.layout()
        // The toolbar lies over the top of the window.
        let room = safeAreaRect
        let middle = room.minY + Self.barHeight / 2
        func place(_ view: NSView, _ x: CGFloat, _ size: NSSize) {
            view.frame = NSRect(x: x, y: middle - size.height / 2, width: size.width, height: size.height)
        }
        var right = room.maxX - 8
        for button in [hideButton, moreButton, sectionButton] {
            right -= 24
            place(button, right, NSSize(width: 22, height: 22))
        }
        let titleSize = title.fittingSize
        let titleWidth = min(titleSize.width, max(0, right - room.minX - 18))
        place(title, room.minX + 14, NSSize(width: titleWidth, height: titleSize.height))
        let countSize = count.fittingSize
        let countLeft = title.frame.maxX + 6
        count.isHidden = countLeft + countSize.width > right
        place(count, countLeft, countSize)

        let foot = shelf.count == 0 ? 0 : Self.footHeight
        files.frame = NSRect(
            x: room.minX, y: room.minY + Self.barHeight, width: room.width,
            height: max(0, room.height - Self.barHeight - foot))
        line.frame = NSRect(x: room.minX + 14, y: files.frame.maxY, width: max(0, room.width - 28), height: 1)
        let height = copyButton.fittingSize.height
        let half = max(0, (room.width - 28 - 8) / 2)
        let top = files.frame.maxY + (foot - height) / 2 + 1
        copyButton.frame = NSRect(x: room.minX + 14, y: top, width: half, height: height)
        moveButton.frame = NSRect(x: room.minX + 22 + half, y: top, width: half, height: height)
    }

    @objc private func sectionClicked(_ sender: Any?) { onNewSection() }
    @objc private func hideClicked(_ sender: Any?) { onHide() }
    @objc private func moreClicked(_ sender: NSButton) { open(onMenu(), below: sender) }
    @objc private func copyClicked(_ sender: NSButton) { open(onWhereTo(false), below: sender) }
    @objc private func moveClicked(_ sender: NSButton) { open(onWhereTo(true), below: sender) }

    private func open(_ menu: NSMenu?, below button: NSButton) {
        menu?.popUp(positioning: nil, at: NSPoint(x: 0, y: button.bounds.maxY + 4), in: button)
    }
}

/// The button of the toolbar: it says how many files are in the Drop Zone, takes more of them, and shows
/// them when the pointer rests on it.
@MainActor
final class ShelfButton: NSButton {
    var onHover: (Bool) -> Void = { _ in }
    /// Files are dragged over it.
    var onDrag: () -> Void = {}
    var onDrop: ([String]) -> Void = { _ in }

    init() {
        super.init(frame: NSRect(x: 0, y: 0, width: 36, height: 28))
        bezelStyle = .toolbar
        imagePosition = .imageLeading
        imageHugsTitle = true
        refusesFirstResponder = true
        setAccessibilityLabel("Drop Zone")
        registerForDraggedTypes(Drops.types)
        addTrackingArea(
            NSTrackingArea(
                rect: .zero, options: [.mouseEnteredAndExited, .activeInKeyWindow, .inVisibleRect], owner: self))
        show(count: 0)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    func show(count: Int) {
        title = count == 0 ? "" : Texts.count(count)
        image = NSImage(systemSymbolName: count == 0 ? "tray" : "tray.full", accessibilityDescription: "Drop Zone")
        setAccessibilityValue(Texts.items(count))
        invalidateIntrinsicContentSize()
    }

    override func mouseEntered(with event: NSEvent) { onHover(true) }
    override func mouseExited(with event: NSEvent) { onHover(false) }

    override func draggingEntered(_ sender: any NSDraggingInfo) -> NSDragOperation {
        guard !Drops.isFromShelf(sender), Drops.canBeKept(sender) else { return [] }
        onDrag()
        return draggingUpdated(sender)
    }

    override func draggingUpdated(_ sender: any NSDraggingInfo) -> NSDragOperation {
        guard !Drops.isFromShelf(sender), Drops.canBeKept(sender) else { return [] }
        onHover(true)
        return Drops.operationForKeeping(sender)
    }

    override func draggingExited(_ sender: (any NSDraggingInfo)?) { onHover(false) }

    override func performDragOperation(_ sender: any NSDraggingInfo) -> Bool {
        let paths = Drops.paths(sender)
        guard !paths.isEmpty else { return false }
        DispatchQueue.main.async { [weak self] in self?.onDrop(paths) }
        return true
    }
}

/// The files of the Drop Zone below its button, for a look or for taking one out while the panel is hidden.
@MainActor
final class ShelfPeek: NSObject, NSPopoverDelegate {
    private let shelf: Shelf
    let files: ShelfView
    private let popover = NSPopover()
    private weak var button: ShelfButton?
    private var later: Task<Void, Never>?
    /// What `later` will do: open or close.
    private var opensLater = false
    private var isDragging = false

    var isUseful: () -> Bool = { true }

    /// So long the pointer rests on the button before something opens, or stays away before it closes.
    static let patience = Duration.milliseconds(260)
    private static let width: CGFloat = 290

    init(shelf: Shelf, icons: FileIcons) {
        self.shelf = shelf
        files = ShelfView(shelf: shelf, icons: icons)
        super.init()
        let holder = HoverView(files)
        holder.onHover = { [weak self] in self?.pointer(isHere: $0) }
        let controller = NSViewController()
        controller.view = holder
        popover.contentViewController = controller
        popover.behavior = .applicationDefined
        popover.animates = false
        popover.delegate = self
    }

    var isOpen: Bool { popover.isShown }

    /// Leaving the button on the way to the files must not close them at once.
    func pointer(isHere: Bool, on button: ShelfButton? = nil) {
        if let button { self.button = button }
        if isHere, isOpen {
            later?.cancel()
            later = nil
            return
        }
        // A drag tells this again and again.
        if later != nil, opensLater == isHere { return }
        later?.cancel()
        opensLater = isHere
        later = Task { [weak self] in
            try? await Task.sleep(for: Self.patience)
            guard let self, !Task.isCancelled else { return }
            later = nil
            if isHere { open() } else { close() }
        }
    }

    /// Files are over the button: it opens even if there is nothing yet, to show where they go.
    func dragged(over button: ShelfButton) {
        self.button = button
        isDragging = true
        open()
    }

    private func open() {
        guard !isOpen, isUseful(), shelf.count > 0 || isDragging, let button, button.window != nil else { return }
        shelf.look()
        files.rebuild()
        fit()
        popover.show(relativeTo: button.bounds, of: button, preferredEdge: .maxY)
    }

    func close() {
        later?.cancel()
        later = nil
        isDragging = false
        popover.close()
    }

    /// The files have changed.
    func update() {
        guard isOpen else { return }
        files.rebuild()
        if shelf.count == 0, !isDragging { close() } else { fit() }
    }

    private func fit() {
        let window = button?.window?.frame.height ?? 600
        let least: CGFloat = shelf.count == 0 ? 86 : 0
        files.layoutSubtreeIfNeeded()
        popover.contentSize = NSSize(
            width: Self.width, height: min(max(least, files.contentHeight + 8), max(120, window * 0.6)))
    }

    func popoverDidClose(_ notification: Notification) { isDragging = false }

    /// Tells when the pointer comes and goes, also with files on it.
    private final class HoverView: NSView {
        var onHover: (Bool) -> Void = { _ in }
        private let files: NSView

        init(_ files: NSView) {
            self.files = files
            super.init(frame: NSRect(x: 0, y: 0, width: 290, height: 200))
            addSubview(files)
            addTrackingArea(
                NSTrackingArea(
                    rect: .zero, options: [.mouseEnteredAndExited, .activeAlways, .inVisibleRect], owner: self))
        }

        @available(*, unavailable)
        required init?(coder: NSCoder) {
            fatalError("made in code")
        }

        override func layout() {
            super.layout()
            files.frame = bounds.insetBy(dx: 0, dy: 4)
        }

        override func mouseEntered(with event: NSEvent) { onHover(true) }
        override func mouseExited(with event: NSEvent) { onHover(false) }
    }
}
