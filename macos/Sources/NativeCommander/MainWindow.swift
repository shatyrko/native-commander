import AppKit

/// The window with the keys that are in no menu.
@MainActor
final class MainWindow: NSWindow {
    weak var commands: Commands?

    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        guard let commands, let key = Key(event) else { return super.performKeyEquivalent(with: event) }
        if let text = firstResponder as? NSTextView, text.isEditable {
            // In a text these keys go through the text, although the menu bar has other plans for them.
            let moves = ["left", "right", "up", "down", "delete", "forwarddelete"].contains(key.name)
            if moves, key.modifiers.contains(.command) {
                text.keyDown(with: event)
                return true
            }
            return super.performKeyEquivalent(with: event)
        }
        if super.performKeyEquivalent(with: event) { return true }
        // The first key of a command is in the menu bar, which comes next.
        guard key.worksEverywhere, let command = commands.command(for: key),
            command.keys.first(where: \.worksEverywhere) != key
        else { return false }
        return commands.run(command)
    }
}

/// A window that comes out of the title bar and asks something. It can have a key that means yes, so that
/// F5 opens the plan of a copy and F5 again starts it.
@MainActor
final class SheetWindow: NSWindow {
    var yesKeys: [Key] = []
    var onYes: () -> Void = {}

    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        if let key = Key(event), yesKeys.contains(key) {
            onYes()
            return true
        }
        return super.performKeyEquivalent(with: event)
    }

    override func keyDown(with event: NSEvent) {
        if !performKeyEquivalent(with: event) { super.keyDown(with: event) }
    }
}

/// Both panes with the bar of the jobs below them, placed by hand.
@MainActor
final class PanesView: NSView, NSSplitViewDelegate {
    private let split = NSSplitView()
    private let bar: NSView
    private var panes: [PaneView]
    var onMove: () -> Void = {}

    /// The share of the left pane, from 0 to 1.
    var share = 0.5 { didSet { place() } }
    /// The number of the pane that is shown alone.
    var alone: Int? { didSet { showPanes() } }
    var isBarShown = false {
        didSet {
            guard isBarShown != oldValue else { return }
            bar.isHidden = !isBarShown
            place()
        }
    }
    private var isPlacing = false

    init(panes: [PaneView], bar: NSView) {
        self.panes = panes
        self.bar = bar
        super.init(frame: NSRect(x: 0, y: 0, width: 900, height: 600))
        split.isVertical = true
        split.dividerStyle = .thin
        split.delegate = self
        panes.forEach(split.addSubview)
        addSubview(split)
        bar.isHidden = true
        addSubview(bar)
        place()
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    func swap() {
        panes.reverse()
        if let alone { self.alone = 1 - alone }
        panes.forEach { $0.removeFromSuperview() }
        panes.forEach(split.addSubview)
        showPanes()
    }

    private func showPanes() {
        for (index, pane) in panes.enumerated() {
            pane.isHidden = alone.map { $0 != index } ?? false
            pane.isAlone = alone != nil
        }
        place()
    }

    private func place() {
        // Below the title bar and the toolbar.
        let room = safeAreaRect
        guard room.width > 100, room.height > 100 else { return }
        isPlacing = true
        let barHeight = isBarShown ? JobBar.height : 0
        bar.frame = NSRect(x: room.minX, y: room.minY, width: room.width, height: JobBar.height)
        split.frame = NSRect(
            x: room.minX + 4, y: room.minY + barHeight + 3, width: room.width - 8,
            height: room.height - barHeight - 5)
        placePanes()
        isPlacing = false
    }

    private func placePanes() {
        let (size, line) = (split.bounds.size, split.dividerThickness)
        if let alone {
            panes[alone].frame = split.bounds
        } else {
            let left = ((size.width - line) * share).rounded()
            panes[0].frame = NSRect(x: 0, y: 0, width: left, height: size.height)
            panes[1].frame = NSRect(
                x: left + line, y: 0, width: size.width - left - line, height: size.height)
        }
        split.needsDisplay = true
    }

    override func resizeSubviews(withOldSize oldSize: NSSize) { place() }

    override func layout() {
        super.layout()
        place()
    }

    // MARK: NSSplitViewDelegate

    func splitView(_ splitView: NSSplitView, resizeSubviewsWithOldSize oldSize: NSSize) { placePanes() }

    func splitView(
        _ splitView: NSSplitView, constrainMinCoordinate proposed: CGFloat, ofSubviewAt index: Int
    ) -> CGFloat { min(180, splitView.bounds.width / 3) }

    func splitView(
        _ splitView: NSSplitView, constrainMaxCoordinate proposed: CGFloat, ofSubviewAt index: Int
    ) -> CGFloat { max(splitView.bounds.width - 180, splitView.bounds.width * 2 / 3) }

    /// The line between the panes is thin, but it can be caught in the gap around it.
    func splitView(
        _ splitView: NSSplitView, effectiveRect proposed: NSRect, forDrawnRect drawn: NSRect,
        ofDividerAt index: Int
    ) -> NSRect { drawn.insetBy(dx: -4, dy: 0) }

    func splitViewDidResizeSubviews(_ notification: Notification) {
        guard !isPlacing, alone == nil, notification.userInfo?["NSSplitViewDividerIndex"] != nil else {
            return
        }
        let width = split.bounds.width - split.dividerThickness
        guard width > 0 else { return }
        isPlacing = true
        share = min(max(0.1, panes[0].frame.width / width), 0.9)
        isPlacing = false
        onMove()
    }
}
