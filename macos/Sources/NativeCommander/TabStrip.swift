import AppKit

/// The tabs of a pane, drawn like those of the Finder: all of the same width, the current one raised.
@MainActor
final class TabStrip: NSView {
    static let height: CGFloat = 28

    var titles: [String] = [] { didSet { changed(titles != oldValue) } }
    var current = 0 { didSet { changed(current != oldValue) } }

    var onChoose: (Int) -> Void = { _ in }
    var onClose: (Int) -> Void = { _ in }
    var onNew: () -> Void = {}
    var onMove: (Int, Int) -> Void = { _, _ in }
    var onMenu: (Int) -> NSMenu? = { _ in nil }
    /// Files were dropped on a tab.
    var folderOfTab: (Int) -> String? = { _ in nil }
    var onDrop: ([String], String, Bool) -> Void = { _, _, _ in }

    private var hovered: Int?
    private var isCloseHovered = false
    private var isPlusHovered = false
    private var dragged: Int?
    private var openLater: Task<Void, Never>?

    override init(frame: NSRect) {
        super.init(frame: frame)
        registerForDraggedTypes(Drops.types)
        setAccessibilityRole(.tabGroup)
        setAccessibilityLabel("Tabs")
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    override var isFlipped: Bool { true }

    private func changed(_ isDifferent: Bool) {
        guard isDifferent else { return }
        needsDisplay = true
        NSAccessibility.post(element: self, notification: .layoutChanged)
    }

    // MARK: Places

    private var plusRect: NSRect {
        NSRect(x: bounds.maxX - 28, y: 2, width: 26, height: Self.height - 4)
    }

    private func rect(_ index: Int) -> NSRect {
        let room = bounds.width - 32
        let width = room / CGFloat(max(1, titles.count))
        return NSRect(x: CGFloat(index) * width, y: 2, width: width, height: Self.height - 4)
    }

    private func closeRect(_ index: Int) -> NSRect {
        let tab = rect(index)
        return NSRect(x: tab.minX + 6, y: tab.midY - 8, width: 16, height: 16)
    }

    private func index(at point: NSPoint) -> Int? {
        titles.indices.first { rect($0).contains(point) }
    }

    // MARK: Looks

    override func draw(_ dirtyRect: NSRect) {
        let track = NSRect(x: 0, y: 2, width: bounds.width - 32, height: Self.height - 4)
        NSColor.quaternarySystemFill.setFill()
        NSBezierPath(roundedRect: track, xRadius: 7, yRadius: 7).fill()
        for index in titles.indices { drawTab(index) }
        if isPlusHovered {
            NSColor.quaternarySystemFill.setFill()
            NSBezierPath(roundedRect: plusRect, xRadius: 6, yRadius: 6).fill()
        }
        draw(symbol: "plus", in: plusRect, size: 12, color: .secondaryLabelColor)
    }

    private func drawTab(_ index: Int) {
        let place = rect(index)
        let isCurrent = index == current
        if isCurrent {
            let raised = NSBezierPath(
                roundedRect: place.insetBy(dx: 1.5, dy: 1.5), xRadius: 6, yRadius: 6)
            NSGraphicsContext.saveGraphicsState()
            let shadow = NSShadow()
            shadow.shadowColor = .black.withAlphaComponent(0.18)
            shadow.shadowBlurRadius = 1.5
            shadow.shadowOffset = NSSize(width: 0, height: -0.5)
            shadow.set()
            NSColor.controlColor.blended(withFraction: 0.5, of: .controlBackgroundColor)?.setFill()
            raised.fill()
            NSGraphicsContext.restoreGraphicsState()
        } else if index > 0, index != current + 1 {
            NSColor.separatorColor.setFill()
            NSRect(x: place.minX, y: place.minY + 6, width: 1, height: place.height - 12).fill()
        }
        let style = NSMutableParagraphStyle()
        style.alignment = .center
        style.lineBreakMode = .byTruncatingMiddle
        let font = NSFont.systemFont(ofSize: 11.5, weight: isCurrent ? .medium : .regular)
        let title = titles[index] as NSString
        let height = title.size(withAttributes: [.font: font]).height
        title.draw(
            in: NSRect(
                x: place.minX + 24, y: (place.midY - height / 2).rounded(), width: place.width - 48,
                height: height),
            withAttributes: [
                .font: font, .paragraphStyle: style,
                .foregroundColor: isCurrent ? NSColor.labelColor : .secondaryLabelColor,
            ])
        if hovered == index, titles.count > 1 {
            if isCloseHovered {
                NSColor.tertiarySystemFill.setFill()
                NSBezierPath(roundedRect: closeRect(index), xRadius: 4, yRadius: 4).fill()
            }
            draw(symbol: "xmark", in: closeRect(index), size: 9, color: .secondaryLabelColor)
        }
    }

    private func draw(symbol: String, in place: NSRect, size: CGFloat, color: NSColor) {
        let look = NSImage.SymbolConfiguration(pointSize: size, weight: .medium)
            .applying(.init(paletteColors: [color]))
        guard
            let image = NSImage(systemSymbolName: symbol, accessibilityDescription: nil)?
                .withSymbolConfiguration(look)
        else { return }
        image.draw(
            in: NSRect(
                x: place.midX - image.size.width / 2, y: place.midY - image.size.height / 2,
                width: image.size.width, height: image.size.height),
            from: .zero, operation: .sourceOver, fraction: 1, respectFlipped: true, hints: nil)
    }

    // MARK: The mouse

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(
            NSTrackingArea(
                rect: .zero,
                options: [.mouseMoved, .mouseEnteredAndExited, .activeInKeyWindow, .inVisibleRect],
                owner: self))
    }

    private func hover(_ point: NSPoint?) {
        let index = point.flatMap(index(at:))
        let close = point.map { point in index.map { closeRect($0).contains(point) } ?? false } ?? false
        let plus = point.map(plusRect.contains) ?? false
        guard index != hovered || close != isCloseHovered || plus != isPlusHovered else { return }
        (hovered, isCloseHovered, isPlusHovered) = (index, close, plus)
        needsDisplay = true
    }

    override func mouseMoved(with event: NSEvent) {
        hover(convert(event.locationInWindow, from: nil))
    }

    override func mouseExited(with event: NSEvent) { hover(nil) }

    override func mouseDown(with event: NSEvent) {
        let point = convert(event.locationInWindow, from: nil)
        if plusRect.contains(point) {
            onNew()
        } else if let index = index(at: point) {
            if titles.count > 1, closeRect(index).contains(point) {
                onClose(index)
                return
            }
            dragged = index
            if index != current { onChoose(index) }
        }
    }

    override func mouseDragged(with event: NSEvent) {
        let point = convert(event.locationInWindow, from: nil)
        guard let from = dragged, let to = index(at: NSPoint(x: point.x, y: bounds.midY)), to != from
        else { return }
        dragged = to
        onMove(from, to)
    }

    override func mouseUp(with event: NSEvent) { dragged = nil }

    override func otherMouseUp(with event: NSEvent) {
        // The middle button closes a tab, like in browsers.
        if event.buttonNumber == 2, titles.count > 1,
            let index = index(at: convert(event.locationInWindow, from: nil))
        {
            onClose(index)
        }
    }

    override func menu(for event: NSEvent) -> NSMenu? {
        index(at: convert(event.locationInWindow, from: nil)).flatMap(onMenu)
    }

    // MARK: Files dragged over a tab

    override func draggingUpdated(_ sender: any NSDraggingInfo) -> NSDragOperation {
        let point = convert(sender.draggingLocation, from: nil)
        let index = index(at: point)
        if index != hovered {
            hover(point)
            openLater?.cancel()
            // Waiting over a tab opens it.
            if let index, index != current {
                openLater = Task { [weak self] in
                    try? await Task.sleep(for: .milliseconds(700))
                    if !Task.isCancelled { self?.onChoose(index) }
                }
            }
        }
        guard let folder = index.flatMap(folderOfTab) else { return [] }
        return Drops.operation(for: sender, into: folder)
    }

    override func draggingExited(_ sender: (any NSDraggingInfo)?) {
        openLater?.cancel()
        hover(nil)
    }

    override func performDragOperation(_ sender: any NSDraggingInfo) -> Bool {
        openLater?.cancel()
        let index = index(at: convert(sender.draggingLocation, from: nil))
        hover(nil)
        guard let folder = index.flatMap(folderOfTab) else { return false }
        return Drops.accept(sender, into: folder) { [weak self] in self?.onDrop($0, folder, $1) }
    }

    // MARK: For VoiceOver

    override func isAccessibilityElement() -> Bool { false }

    override func accessibilityChildren() -> [Any]? {
        titles.indices.map { index in
            let tab = TabElement()
            tab.setAccessibilityParent(self)
            tab.setAccessibilityRole(.radioButton)
            tab.setAccessibilityLabel(titles[index])
            tab.setAccessibilityValue(index == current)
            tab.setAccessibilityFrameInParentSpace(rect(index))
            tab.press = { [weak self] in self?.onChoose(index) }
            return tab
        }
    }
}

private final class TabElement: NSAccessibilityElement {
    var press: @MainActor () -> Void = {}

    override func accessibilityPerformPress() -> Bool {
        let press = press
        MainActor.assumeIsolated { press() }
        return true
    }
}
