import AppKit

/// What a row shows.
struct RowContents {
    var texts: [Column: String] = [:]
    var icon: NSImage?
    /// What is in the file, in place of the icon.
    var picture: NSImage?
    /// How deep it lies in opened folders.
    var depth = 0
    /// Nothing for files; for folders whether their contents are shown below.
    var isOpened: Bool?
    var isBroken = false
    /// Hidden files, files that were cut, and files on their way.
    var isPale = false
    var tags: [Int] = []
    /// How much of it is copied, from 0 to 1.
    var share: Double?
    /// In the view with columns the arrow of a folder is at the right edge, because it leads there.
    var isColumn = false
}

/// Where the parts of a name are, in the coordinates of its cell.
enum RowPlaces {
    static let icon: CGFloat = 16
    static let indent: CGFloat = 16
    static let arrow: CGFloat = 14
    static let gap: CGFloat = 5
    /// The titles of the columns stand this far inside too.
    static let textInset: CGFloat = 2

    static func iconLeft(depth: Int, isColumn: Bool = false) -> CGFloat {
        isColumn ? 4 : CGFloat(depth) * indent + arrow
    }
    static func textLeft(depth: Int, isColumn: Bool = false) -> CGFloat {
        iconLeft(depth: depth, isColumn: isColumn) + icon + gap
    }
}

/// One row, drawn as a whole. With a view for every cell it would look the same, but making, placing
/// and removing ten views for each row is what costs the time when a long list scrolls.
final class FileRowView: NSTableRowView {
    private let content: FileRowContent

    init(identifier: NSUserInterfaceItemIdentifier, tableView: NSTableView) {
        content = FileRowContent(tableView: tableView)
        super.init(frame: .zero)
        self.identifier = identifier
        content.frame = bounds
        content.autoresizingMask = [.width, .height]
        addSubview(content)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("rows are made in code")
    }

    func show(_ contents: RowContents, font: NSFont) {
        content.contents = contents
        content.font = font
        content.needsDisplay = true
    }

    /// The columns have other places now.
    func columnsChanged() {
        content.needsDisplay = true
    }

    override var isSelected: Bool {
        didSet { updateColors() }
    }

    override var isEmphasized: Bool {
        didSet { updateColors() }
    }

    // A theme has its own stripes and selection. The table draws the stripes, below the rows.

    override var isOpaque: Bool { Look.now.theme == nil && super.isOpaque }

    override func drawBackground(in dirtyRect: NSRect) {
        if Look.now.theme == nil { super.drawBackground(in: dirtyRect) }
    }

    override func drawSelection(in dirtyRect: NSRect) {
        let look = Look.now
        guard look.theme != nil else { return super.drawSelection(in: dirtyRect) }
        (isEmphasized ? look.selection : look.restingSelection).setFill()
        bounds.intersection(dirtyRect).fill()
    }

    private func updateColors() {
        content.onAccentColor = isSelected && isEmphasized
    }

    override func accessibilityLabel() -> String? {
        Column.allCases.compactMap { content.contents.texts[$0] }.filter { !$0.isEmpty }
            .joined(separator: ", ")
    }
}

/// The icon and the texts of a row. The row itself draws the stripes and the selection behind them.
private final class FileRowContent: NSView {
    var contents = RowContents()
    var font = NSFont.systemFont(ofSize: NSFont.systemFontSize) {
        didSet {
            if font != oldValue { lineHeight = Self.layout.defaultLineHeight(for: font) }
        }
    }
    /// The row is selected in the active list, so the background is dark in every appearance.
    var onAccentColor = false {
        didSet {
            if onAccentColor != oldValue { needsDisplay = true }
        }
    }

    private weak var tableView: NSTableView?
    private static let layout = NSLayoutManager()
    private lazy var lineHeight = Self.layout.defaultLineHeight(for: font)

    init(tableView: NSTableView) {
        self.tableView = tableView
        super.init(frame: .zero)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("rows are made in code")
    }

    override var isFlipped: Bool { true }

    override func draw(_ dirtyRect: NSRect) {
        guard let tableView else { return }
        if let share = contents.share { drawProgress(share) }
        let rowStart = superview?.frame.minX ?? 0
        for (index, tableColumn) in tableView.tableColumns.enumerated() where !tableColumn.isHidden {
            guard let column = Column(rawValue: tableColumn.identifier.rawValue) else { continue }
            var cell = tableView.frameOfCell(atColumn: index, row: 0)
            cell.origin.x -= rowStart
            if column == .name { drawPictures(in: &cell) }
            cell.origin.x += RowPlaces.textInset
            cell.size.width -= 2 * RowPlaces.textInset
            guard cell.width > 0, let text = contents.texts[column], !text.isEmpty else { continue }
            cell.origin.y = ((bounds.height - lineHeight) / 2).rounded()
            cell.size.height = lineHeight
            (text as NSString).draw(in: cell, withAttributes: attributes(of: column))
        }
    }

    /// Draws what stands around a name and leaves the room for the name in `cell`.
    private func drawPictures(in cell: inout NSRect) {
        let depth = contents.depth
        if let isOpened = contents.isOpened {
            let left =
                contents.isColumn
                ? cell.maxX - RowPlaces.arrow : cell.minX + CGFloat(depth) * RowPlaces.indent
            drawArrow(isOpened: isOpened && !contents.isColumn, left: left)
        }
        let size = RowPlaces.icon
        let place = NSRect(
            x: cell.minX + RowPlaces.iconLeft(depth: depth, isColumn: contents.isColumn),
            y: ((bounds.height - size) / 2).rounded(), width: size, height: size)
        let image = contents.picture ?? contents.icon
        image?.draw(
            in: contents.picture.map { Self.fit($0.size, into: place) } ?? place, from: .zero,
            operation: .sourceOver, fraction: contents.isPale ? 0.5 : 1, respectFlipped: true, hints: nil)
        let left = RowPlaces.textLeft(depth: depth, isColumn: contents.isColumn)
        cell.origin.x += left
        cell.size.width -= left + (contents.isColumn ? RowPlaces.arrow : 0)

        var right = cell.maxX - 4
        for color in contents.tags.suffix(3).reversed().compactMap(Tags.color) where cell.width > 40 {
            let dot = NSRect(x: right - 9, y: (bounds.height - 9) / 2, width: 9, height: 9)
            color.setFill()
            NSBezierPath(ovalIn: dot).fill()
            if onAccentColor {
                Look.now.onSelection.setStroke()
                NSBezierPath(ovalIn: dot).stroke()
            }
            right -= 6
            cell.size.width -= 8
        }
    }

    private static func fit(_ size: NSSize, into place: NSRect) -> NSRect {
        guard size.width > 0, size.height > 0 else { return place }
        let scale = min(place.width / size.width, place.height / size.height)
        let (width, height) = (size.width * scale, size.height * scale)
        return NSRect(x: place.midX - width / 2, y: place.midY - height / 2, width: width, height: height)
    }

    private func drawArrow(isOpened: Bool, left: CGFloat) {
        let middle = NSPoint(x: left + 5, y: bounds.midY)
        let path = NSBezierPath()
        if isOpened {
            path.move(to: NSPoint(x: middle.x - 3.5, y: middle.y - 1.75))
            path.line(to: NSPoint(x: middle.x, y: middle.y + 1.75))
            path.line(to: NSPoint(x: middle.x + 3.5, y: middle.y - 1.75))
        } else {
            path.move(to: NSPoint(x: middle.x - 1.75, y: middle.y - 3.5))
            path.line(to: NSPoint(x: middle.x + 1.75, y: middle.y))
            path.line(to: NSPoint(x: middle.x - 1.75, y: middle.y + 3.5))
        }
        path.lineWidth = 1.5
        path.lineCapStyle = .round
        path.lineJoinStyle = .round
        (onAccentColor ? Look.now.onSelection : Look.now.quiet).setStroke()
        path.stroke()
    }

    /// The row fills from the left while its file is copied.
    private func drawProgress(_ share: Double) {
        var filled = bounds.insetBy(dx: 6, dy: 1)
        filled.size.width *= min(max(share, 0), 1)
        let color = onAccentColor ? Look.now.onSelection : Look.now.accent
        color.withAlphaComponent(0.18).setFill()
        NSBezierPath(roundedRect: filled, xRadius: 4, yRadius: 4).fill()
    }

    private func attributes(of column: Column) -> [NSAttributedString.Key: Any] {
        let color: NSColor
        if onAccentColor {
            color = Look.now.onSelection
        } else if contents.isBroken && column == .name {
            color = .systemRed
        } else if contents.isPale || column != .name {
            color = Look.now.second
        } else {
            color = Look.now.text
        }
        return [
            .font: font, .foregroundColor: color,
            .paragraphStyle: Self.paragraphs[column] ?? .default,
        ]
    }

    private static let paragraphs: [Column: NSParagraphStyle] = {
        var styles: [Column: NSParagraphStyle] = [:]
        for column in Column.allCases {
            let style = NSMutableParagraphStyle()
            style.alignment = column == .size ? .right : .left
            // The end of a file name often tells more than its middle.
            let isPath = column == .name || column == .place
            style.lineBreakMode = isPath ? .byTruncatingMiddle : .byTruncatingTail
            styles[column] = style
        }
        return styles
    }()
}
