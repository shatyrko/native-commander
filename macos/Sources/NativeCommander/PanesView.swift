import AppKit

/// The panes with the bar of the jobs below them, placed by hand.
@MainActor
final class PanesView: NSView {
    private let bar: NSView
    private(set) var panes: [PaneView] = []
    private var borders: [BorderView] = []
    /// A person has moved a border.
    var onMove: () -> Void = {}

    private(set) var arrangement = Arrangement()
    /// The number of the pane that is shown alone.
    private(set) var alone: Int?
    /// Something that stands in the place of a pane.
    private var cover: (view: NSView, index: Int)?
    var isBarShown = false {
        didSet {
            guard isBarShown != oldValue else { return }
            bar.isHidden = !isBarShown
            place()
        }
    }

    private static let gap: CGFloat = 2
    private static let least: CGFloat = 150

    init(bar: NSView) {
        self.bar = bar
        super.init(frame: NSRect(x: 0, y: 0, width: 900, height: 600))
        bar.isHidden = true
        addSubview(bar)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    override var isFlipped: Bool { true }

    func show(
        _ panes: [PaneView], _ arrangement: Arrangement, alone: Int?, cover: (view: NSView, index: Int)? = nil
    ) {
        if self.cover?.view !== cover?.view { self.cover?.view.removeFromSuperview() }
        if let view = cover?.view, view.superview !== self {
            addSubview(view, positioned: .below, relativeTo: subviews.first)
        }
        self.cover = cover
        for gone in self.panes where !panes.contains(gone) { gone.removeFromSuperview() }
        for new in panes where new.superview !== self {
            // Below the borders, which reach into the panes a little.
            addSubview(new, positioned: .below, relativeTo: subviews.first)
        }
        (self.panes, self.arrangement, self.alone) = (panes, arrangement, alone)
        for (index, pane) in panes.enumerated() {
            pane.isHidden = alone.map { $0 != index } ?? (cover?.index == index)
            pane.isAlone = alone != nil || panes.count == 1
        }
        place()
    }

    /// Where the panes are, below the title bar and the toolbar.
    private var area: NSRect {
        let room = safeAreaRect
        let barHeight = isBarShown ? JobBar.height : 0
        return NSRect(
            x: room.minX + 4, y: room.minY + 2, width: max(0, room.width - 8),
            height: max(0, room.height - barHeight - 5))
    }

    private func place() {
        let (room, area) = (safeAreaRect, area)
        guard area.width > 100, area.height > 100 else { return }
        bar.frame = NSRect(
            x: room.minX, y: room.maxY - JobBar.height, width: room.width, height: JobBar.height)
        if let alone {
            if panes.indices.contains(alone) { panes[alone].frame = area }
            show([])
            return
        }
        let places = arrangement.places(in: area, gap: Self.gap, least: Self.least)
        for (pane, place) in zip(panes, places) where pane.frame != place { pane.frame = place }
        if let cover, places.indices.contains(cover.index), cover.view.frame != places[cover.index] {
            cover.view.frame = places[cover.index]
        }
        show(arrangement.borders(in: area, gap: Self.gap, least: Self.least))
    }

    private func show(_ borders: [Arrangement.Border]) {
        while self.borders.count > borders.count { self.borders.removeLast().removeFromSuperview() }
        while self.borders.count < borders.count {
            let view = BorderView(panes: self)
            addSubview(view)
            self.borders.append(view)
        }
        for (view, border) in zip(self.borders, borders) {
            view.border = border
            // The gap is narrow, but it can be caught in the space around it.
            let place = border.place.insetBy(dx: border.isUpright ? -3 : 0, dy: border.isUpright ? 0 : -3)
            if view.frame != place {
                view.frame = place
                window?.invalidateCursorRects(for: view)
            }
        }
    }

    fileprivate func drag(_ border: Arrangement.Border, to point: NSPoint) {
        arrangement.drag(border, to: point, in: area, gap: Self.gap, least: Self.least)
        place()
    }

    fileprivate func even(_ border: Arrangement.Border) {
        arrangement.even(border)
        place()
        onMove()
    }

    override func resizeSubviews(withOldSize oldSize: NSSize) { place() }

    override func layout() {
        super.layout()
        place()
    }

    /// Between the panes the window can be moved with, as everywhere on its ground.
    override var mouseDownCanMoveWindow: Bool { true }
}

/// The space between two panes. Dragging it changes both, and a double click makes them equal.
@MainActor
private final class BorderView: NSView {
    var border = Arrangement.Border(place: .zero, group: 0, pane: nil, isUpright: true)
    private weak var panes: PanesView?
    private var isMoved = false

    init(panes: PanesView) {
        self.panes = panes
        super.init(frame: .zero)
        setAccessibilityElement(true)
        setAccessibilityRole(.splitter)
        setAccessibilityLabel("Border between panes")
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    override var mouseDownCanMoveWindow: Bool { false }

    override func resetCursorRects() {
        addCursorRect(bounds, cursor: border.isUpright ? .resizeLeftRight : .resizeUpDown)
    }

    override func mouseDown(with event: NSEvent) {
        isMoved = false
        if event.clickCount == 2 { panes?.even(border) }
    }

    override func mouseDragged(with event: NSEvent) {
        guard let panes else { return }
        isMoved = true
        panes.drag(border, to: panes.convert(event.locationInWindow, from: nil))
    }

    override func mouseUp(with event: NSEvent) {
        if isMoved { panes?.onMove() }
    }
}
