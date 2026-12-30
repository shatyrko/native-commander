import AppKit

/// The way into the Drop Zone while it is hidden: it comes at the right edge of the panes as long as files
/// are dragged over the window, and grows under the pointer.
@MainActor
final class ShelfEdge: NSView {
    private let shelf: Shelf
    private let ground = NSVisualEffectView()
    private let picture = NSImageView()
    private let title = NSTextField(labelWithString: "Drop Zone")
    private let detail = NSTextField(labelWithString: "")
    private var going: Task<Void, Never>?
    /// The number of the drag that was looked at, and whether it brings files that can be taken.
    private var known: (drag: Int, isTaken: Bool)?
    private(set) var isWanted = false
    private var isOver = false

    /// Where the panes are, in the view that this one is in.
    var room: () -> NSRect = { .zero }
    var isUseful: () -> Bool = { true }
    var onDrop: ([String]) -> Void = { _ in }

    private static let narrow: CGFloat = 46
    private static let wide: CGFloat = 148
    private static let tall: CGFloat = 168
    /// A drag tells every moment where it is. After this silence it is over, or it is somewhere else.
    static let patience = Duration.milliseconds(600)

    init(shelf: Shelf) {
        self.shelf = shelf
        super.init(frame: NSRect(x: 0, y: 0, width: Self.narrow, height: Self.tall))
        isHidden = true
        alphaValue = 0
        wantsLayer = true
        ground.material = .popover
        ground.state = .active
        ground.wantsLayer = true
        ground.layer?.cornerRadius = 12
        ground.layer?.masksToBounds = true
        ground.autoresizingMask = [.width, .height]
        ground.frame = bounds
        picture.image = NSImage(systemSymbolName: "tray.and.arrow.down", accessibilityDescription: nil)
        picture.symbolConfiguration = .init(pointSize: 18, weight: .regular)
        title.font = .boldSystemFont(ofSize: NSFont.systemFontSize)
        detail.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        detail.textColor = .secondaryLabelColor
        for text in [title, detail] { text.alignment = .center }
        for view in [ground, picture, title, detail] { addSubview(view) }
        registerForDraggedTypes(Drops.types)
        setAccessibilityElement(true)
        setAccessibilityRole(.group)
        setAccessibilityLabel("Drop Zone")
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    override var isFlipped: Bool { true }

    // MARK: Coming and going

    /// Something is dragged over the window, or it was dropped there.
    func hover(_ info: (any NSDraggingInfo)?) {
        going?.cancel()
        guard let info else {
            come(false)
            return
        }
        if known?.drag != info.draggingSequenceNumber {
            known = (info.draggingSequenceNumber, !Drops.isFromShelf(info) && Drops.canBeKept(info))
        }
        guard known?.isTaken == true, isUseful() else {
            come(false)
            return
        }
        come(true)
        going = Task { [weak self] in
            try? await Task.sleep(for: Self.patience)
            if !Task.isCancelled { self?.come(false) }
        }
    }

    private func come(_ wanted: Bool) {
        guard wanted != isWanted else { return }
        isWanted = wanted
        if wanted {
            superview?.addSubview(self, positioned: .above, relativeTo: nil)
            isHidden = false
            fill()
            // It comes a little from the side.
            frame = place.offsetBy(dx: 14, dy: 0)
        } else {
            isOver = false
        }
        move { [weak self] in
            guard let self, !isWanted else { return }
            isHidden = true
        }
    }

    private func setOver(_ over: Bool) {
        guard over != isOver else { return }
        isOver = over
        fill()
        move()
    }

    private var place: NSRect {
        let room = room()
        let size = NSSize(
            width: isOver ? Self.wide : Self.narrow, height: min(Self.tall, max(60, room.height - 16)))
        return NSRect(
            x: room.maxX - size.width - 8, y: room.midY - size.height / 2, width: size.width,
            height: size.height)
    }

    private func move(_ done: @escaping @MainActor () -> Void = {}) {
        let isQuick = NSWorkspace.shared.accessibilityDisplayShouldReduceMotion
        NSAnimationContext.runAnimationGroup { context in
            context.duration = isQuick ? 0 : 0.14
            context.timingFunction = CAMediaTimingFunction(name: .easeOut)
            animator().frame = isWanted ? place : place.offsetBy(dx: 14, dy: 0)
            animator().alphaValue = isWanted ? 1 : 0
        } completionHandler: {
            MainActor.assumeIsolated { done() }
        }
    }

    // MARK: What it looks like

    private func fill() {
        picture.contentTintColor = isOver ? .controlAccentColor : .secondaryLabelColor
        title.isHidden = !isOver
        let count = shelf.count
        detail.stringValue =
            isOver ? (count == 0 ? "Take along" : Texts.items(count)) : count == 0 ? "" : Texts.count(count)
        ground.layer?.borderWidth = isOver ? 2 : 1
        updateColors()
        needsLayout = true
    }

    private func updateColors() {
        effectiveAppearance.performAsCurrentDrawingAppearance {
            let color = isOver ? NSColor.controlAccentColor : .separatorColor
            ground.layer?.borderColor = color.cgColor
        }
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        updateColors()
    }

    override func layout() {
        super.layout()
        let lines = [title, detail].filter { !$0.isHidden && !$0.stringValue.isEmpty }
        let height = 24 + lines.reduce(CGFloat(lines.isEmpty ? 0 : 6)) { $0 + $1.fittingSize.height + 2 }
        var top = (bounds.height - height) / 2
        picture.frame = NSRect(x: 0, y: top, width: bounds.width, height: 24)
        top += 30
        for line in lines {
            line.frame = NSRect(x: 2, y: top, width: bounds.width - 4, height: line.fittingSize.height)
            top += line.frame.height + 2
        }
    }

    // MARK: Taking files

    override func draggingEntered(_ sender: any NSDraggingInfo) -> NSDragOperation {
        // On its way out it takes nothing more.
        guard isWanted else { return [] }
        setOver(true)
        return draggingUpdated(sender)
    }

    override func draggingUpdated(_ sender: any NSDraggingInfo) -> NSDragOperation {
        guard isWanted else { return [] }
        hover(sender)
        return Drops.operationForKeeping(sender)
    }

    override func draggingExited(_ sender: (any NSDraggingInfo)?) { setOver(false) }

    override func performDragOperation(_ sender: any NSDraggingInfo) -> Bool {
        let paths = Drops.paths(sender)
        hover(nil)
        guard !paths.isEmpty else { return false }
        // The other program waits until this returns.
        DispatchQueue.main.async { [weak self] in self?.onDrop(paths) }
        return true
    }
}
