import AppKit

/// The place of the parts of a pane. Everything is placed by hand: with constraints around the list, every
/// row that appears would take part in them.
@MainActor
final class PaneView: NSView {
    let strip = TabStrip()
    let path = PathBar()
    let search = SearchBar()
    let count = NSTextField(labelWithString: "")
    var onClick: () -> Void = {}

    /// The fields of a search, below the path.
    var isSearchShown: Bool {
        get { !search.isHidden }
        set {
            guard newValue == search.isHidden else { return }
            search.isHidden = !newValue
            needsLayout = true
        }
    }
    var isStripShown = false {
        didSet {
            strip.isHidden = !isStripShown
            if isStripShown != oldValue { place() }
        }
    }
    /// Whether this is the pane that gets the keys.
    var isActive = false { didSet { needsDisplay = true } }
    var style = Settings.PaneStyle.outline {
        didSet {
            place()
            needsDisplay = true
        }
    }
    /// The keys go to something else than a pane, such as the terminal.
    var areKeysElsewhere = false { didSet { if areKeysElsewhere != oldValue { needsDisplay = true } } }
    /// With a single pane nobody has to be told which one is active.
    var isAlone = false { didSet { needsDisplay = true } }
    /// Whether files go here from the active pane. It is said only where that is not obvious.
    var isDestination = false {
        didSet {
            destination.isHidden = !isDestination
            place()
        }
    }
    /// The name of a color for the ground, or nothing.
    var tint = "" {
        didSet {
            tintView.color = Self.tints.first { $0.name == tint }?.color
        }
    }

    static let tints: [(name: String, color: NSColor)] = [
        ("Red", .systemRed), ("Orange", .systemOrange), ("Yellow", .systemYellow),
        ("Green", .systemGreen), ("Blue", .systemBlue), ("Purple", .systemPurple), ("Pink", .systemPink),
    ]

    private let destination = NSImageView()
    private let tintView = TintView()
    private var list: NSView?
    private var message: MessageView?

    private static let countHeight: CGFloat = 22
    fileprivate static let radius: CGFloat = 8

    override init(frame: NSRect) {
        super.init(frame: frame)
        strip.isHidden = true
        search.isHidden = true
        count.font = .monospacedDigitSystemFont(ofSize: NSFont.smallSystemFontSize, weight: .regular)
        count.textColor = .secondaryLabelColor
        count.alignment = .center
        count.lineBreakMode = .byTruncatingTail
        destination.image = NSImage(
            systemSymbolName: "square.and.arrow.down", accessibilityDescription: "Destination")
        destination.contentTintColor = .controlAccentColor
        destination.toolTip = "Files are copied and moved here"
        destination.isHidden = true
        [strip, path, search, count, destination, tintView].forEach(addSubview)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    override var isFlipped: Bool { true }

    func put(_ list: NSView) {
        self.list = list
        addSubview(list, positioned: .below, relativeTo: tintView)
    }

    func looksChanged() {
        count.textColor = Look.now.second
        destination.contentTintColor = Look.now.accent
        message?.looksChanged()
        strip.needsDisplay = true
        list?.needsDisplay = true
        needsDisplay = true
    }

    private var headerHeight: CGFloat {
        PathBar.height + 6 + (isStripShown ? TabStrip.height : 0)
    }

    private func place() {
        let inner = bounds.insetBy(dx: 3, dy: 3)
        guard inner.width > 40, inner.height > 70 else { return }
        var top = inner.minY + 3
        if isStripShown {
            strip.frame = NSRect(
                x: inner.minX + 6, y: top, width: inner.width - 8, height: TabStrip.height)
            top += TabStrip.height
        }
        path.frame = NSRect(x: inner.minX + 4, y: top, width: inner.width - 8, height: PathBar.height)
        var listTop = inner.minY + headerHeight
        if isSearchShown {
            let width = inner.width - 16
            let height = min(search.height(for: width), inner.height / 2)
            search.frame = NSRect(x: inner.minX + 8, y: listTop + 2, width: width, height: height)
            search.place()
            listTop += height + 4
        }
        let listBottom = inner.maxY - Self.countHeight
        let listPlace = NSRect(
            x: inner.minX + 1, y: listTop, width: inner.width - 2, height: listBottom - listTop)
        list?.frame = listPlace
        tintView.frame = bounds.insetBy(dx: 2, dy: 2)
        message?.frame = listPlace
        let height = count.intrinsicContentSize.height
        count.frame = NSRect(
            x: inner.minX + 8, y: listBottom + ((Self.countHeight - height) / 2).rounded(),
            width: inner.width - 16, height: height)
        destination.frame = NSRect(
            x: inner.maxX - 26, y: listBottom + ((Self.countHeight - 16) / 2).rounded(), width: 18,
            height: 16)
    }

    override func resizeSubviews(withOldSize oldSize: NSSize) { place() }

    override func layout() {
        super.layout()
        place()
    }

    override func draw(_ dirtyRect: NSRect) {
        let shape = NSBezierPath(
            roundedRect: bounds.insetBy(dx: 2, dy: 2), xRadius: Self.radius, yRadius: Self.radius)
        let look = Look.now
        look.ground.setFill()
        shape.fill()

        let isMarked = isActive && !isAlone && !areKeysElsewhere
        if style == .painted {
            NSGraphicsContext.saveGraphicsState()
            shape.addClip()
            let color = isMarked ? look.accent.withAlphaComponent(0.22) : look.fill
            color.setFill()
            NSRect(x: 0, y: 0, width: bounds.width, height: headerHeight + 3).fill()
            NSGraphicsContext.restoreGraphicsState()
        }
        if isMarked, style == .outline {
            look.accent.setStroke()
            shape.lineWidth = 2
        } else {
            look.line.setStroke()
            shape.lineWidth = 1
        }
        shape.stroke()
    }

    override func mouseDown(with event: NSEvent) { onClick() }

    /// Instead of the list; nothing shows the list again.
    func showMessage(
        _ title: String?, detail: String = "", buttons: [(String, @MainActor () -> Void)] = []
    ) {
        // How far a search is, is told many times in a second.
        if title == message?.title, buttons.isEmpty, detail.isEmpty { return }
        message?.removeFromSuperview()
        message = nil
        list?.isHidden = false
        guard let title else { return }
        let message = MessageView(title: title, detail: detail, buttons: buttons)
        message.onClick = { [weak self] in self?.onClick() }
        self.message = message
        addSubview(message)
        place()
    }

    /// For the tests.
    var shownMessage: String? { message?.title }
}

/// A breath of color over the whole pane. Clicks go through it.
@MainActor
private final class TintView: NSView {
    var color: NSColor? { didSet { needsDisplay = true } }

    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    override func draw(_ dirtyRect: NSRect) {
        guard let color else { return }
        color.withAlphaComponent(0.1).setFill()
        NSBezierPath(roundedRect: bounds, xRadius: PaneView.radius, yRadius: PaneView.radius).fill()
    }
}

/// Why there is no list, in the middle of the pane. It lies over the empty list, which keeps the keys.
@MainActor
private final class MessageView: NSView {
    let title: String
    var onClick: () -> Void = {}
    private let heading: NSTextField
    private let text: NSTextField
    private let stack: NSStackView
    private let actions: [@MainActor () -> Void]

    func looksChanged() {
        heading.textColor = Look.now.second
        text.textColor = Look.now.quiet
    }

    init(title: String, detail: String, buttons: [(String, @MainActor () -> Void)]) {
        self.title = title
        actions = buttons.map(\.1)
        heading = NSTextField(wrappingLabelWithString: title)
        heading.font = .systemFont(ofSize: 15, weight: .semibold)
        heading.alignment = .center
        heading.isSelectable = false
        text = NSTextField(wrappingLabelWithString: detail)
        text.alignment = .center
        let row = NSStackView()
        row.spacing = 8
        stack = NSStackView(views: [heading, text, row])
        stack.orientation = .vertical
        stack.spacing = 8
        super.init(frame: .zero)
        looksChanged()
        text.isHidden = detail.isEmpty
        row.isHidden = buttons.isEmpty
        for (index, button) in buttons.enumerated() {
            let view = NSButton(title: button.0, target: self, action: #selector(pressed(_:)))
            view.tag = index
            row.addArrangedSubview(view)
        }
        addSubview(stack)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    override func resizeSubviews(withOldSize oldSize: NSSize) {
        let width = min(bounds.width - 40, 380)
        guard width > 0 else { return }
        for case let label as NSTextField in stack.arrangedSubviews {
            label.preferredMaxLayoutWidth = width
        }
        let height = stack.fittingSize.height
        stack.frame = NSRect(
            x: ((bounds.width - width) / 2).rounded(), y: ((bounds.height - height) / 2).rounded(),
            width: width, height: height)
    }

    @objc private func pressed(_ sender: NSButton) { actions[sender.tag]() }

    override func mouseDown(with event: NSEvent) { onClick() }
}
