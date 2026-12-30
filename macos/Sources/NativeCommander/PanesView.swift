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

    /// What stands below the panes, or in place of all of them when it is large.
    private let below: NSView
    private lazy var edge = EdgeView(panes: self)
    private(set) var isBelowShown = false
    private var isBelowMoving = false
    var isBelowLarge = false {
        didSet {
            guard isBelowLarge != oldValue else { return }
            isBelowMoving = false
            hideCovered()
            place()
        }
    }
    /// A person has changed the height.
    var onHeight: () -> Void = {}
    var belowHeight = PanesView.usualHeight {
        didSet {
            isBelowMoving = false
            place()
        }
    }

    static let usualHeight: CGFloat = 260
    private static let leastHeight: CGFloat = 96
    private static let gap: CGFloat = 2
    private static let least: CGFloat = 150

    init(bar: NSView, below: NSView) {
        (self.bar, self.below) = (bar, below)
        super.init(frame: NSRect(x: 0, y: 0, width: 900, height: 600))
        for view in [below, bar, edge] {
            view.isHidden = true
            addSubview(view)
        }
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
        for pane in panes { pane.isAlone = alone != nil || panes.count == 1 }
        hideCovered()
        place()
    }

    private func hideCovered() {
        let isAllCovered = isBelowShown && isBelowLarge
        for (index, pane) in panes.enumerated() {
            pane.isHidden = isAllCovered || (alone.map { $0 != index } ?? (cover?.index == index))
        }
        cover?.view.isHidden = isAllCovered
        for border in borders { border.isHidden = isAllCovered }
        edge.isHidden = !isBelowShown || isBelowLarge
    }

    /// Below the title bar and the toolbar, and above the bar of the jobs.
    private var whole: NSRect {
        let room = safeAreaRect
        let barHeight = isBarShown ? JobBar.height : 0
        return NSRect(
            x: room.minX + 4, y: room.minY + 2, width: max(0, room.width - 8),
            height: max(0, room.height - barHeight - 5))
    }

    private var belowPlace: NSRect {
        let whole = whole
        if isBelowLarge { return whole }
        let height = min(max(belowHeight, Self.leastHeight), max(Self.leastHeight, whole.height - Self.least))
        return NSRect(x: whole.minX, y: whole.maxY - height, width: whole.width, height: height)
    }

    /// Where the panes are.
    private var area: NSRect {
        var area = whole
        if isBelowShown, !isBelowLarge { area.size.height = belowPlace.minY - Self.gap - area.minY }
        return area
    }

    /// The panes take their new places at once and only this one moves: that is one picture to push around
    /// instead of several lists to lay out again and again.
    func showBelow(_ shown: Bool, isMoving: Bool) {
        guard shown != isBelowShown else { return }
        isBelowShown = shown
        if shown { below.isHidden = false }
        isBelowMoving = false
        hideCovered()
        place()
        guard isMoving, !NSWorkspace.shared.accessibilityDisplayShouldReduceMotion else {
            below.isHidden = !shown
            return
        }
        let there = belowPlace
        let away = NSRect(x: there.minX, y: bounds.maxY, width: there.width, height: there.height)
        isBelowMoving = true
        below.frame = shown ? away : there
        NSAnimationContext.runAnimationGroup { context in
            context.duration = 0.16
            context.timingFunction = CAMediaTimingFunction(name: .easeOut)
            below.animator().setFrameOrigin(shown ? there.origin : away.origin)
        } completionHandler: { [weak self] in
            MainActor.assumeIsolated { self?.belowMoved(shown) }
        }
    }

    private func belowMoved(_ shown: Bool) {
        // Meanwhile it may have been called back.
        guard shown == isBelowShown else { return }
        isBelowMoving = false
        below.isHidden = !shown
        place()
    }

    private func place() {
        let (room, area) = (safeAreaRect, area)
        guard area.width > 100, area.height > 60 else { return }
        bar.frame = NSRect(
            x: room.minX, y: room.maxY - JobBar.height, width: room.width, height: JobBar.height)
        if isBelowShown, !isBelowMoving {
            let there = belowPlace
            if below.frame != there { below.frame = there }
            let grip = NSRect(x: there.minX, y: there.minY - 4, width: there.width, height: 7)
            if edge.frame != grip {
                edge.frame = grip
                window?.invalidateCursorRects(for: edge)
            }
        }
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
            view.isHidden = isBelowShown && isBelowLarge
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

    /// The upper edge of what is below goes to this height of the window.
    fileprivate func dragBelow(to y: CGFloat) {
        belowHeight = min(max(whole.maxY - y, Self.leastHeight), whole.height - Self.least)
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

/// The upper edge of what stands below the panes. Dragging it changes the height, and a double click brings
/// back the usual one.
@MainActor
private final class EdgeView: NSView {
    private weak var panes: PanesView?
    private var isMoved = false

    init(panes: PanesView) {
        self.panes = panes
        super.init(frame: .zero)
        setAccessibilityElement(true)
        setAccessibilityRole(.splitter)
        setAccessibilityLabel("Border above the terminal")
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    override var mouseDownCanMoveWindow: Bool { false }

    override func resetCursorRects() { addCursorRect(bounds, cursor: .resizeUpDown) }

    override func mouseDown(with event: NSEvent) {
        isMoved = false
        guard event.clickCount == 2, let panes else { return }
        panes.belowHeight = PanesView.usualHeight
        panes.onHeight()
    }

    override func mouseDragged(with event: NSEvent) {
        guard let panes else { return }
        isMoved = true
        panes.dragBelow(to: panes.convert(event.locationInWindow, from: nil).y)
    }

    override func mouseUp(with event: NSEvent) {
        if isMoved { panes?.onHeight() }
    }
}
