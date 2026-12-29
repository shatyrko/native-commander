import AppKit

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

    /// `texts` has one text for each column.
    func show(_ texts: [String], icon: NSImage?, dimmed: Bool) {
        content.texts = texts
        content.icon = icon
        content.dimmed = dimmed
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

    private func updateColors() {
        content.onAccentColor = isSelected && isEmphasized
    }

    override func accessibilityLabel() -> String? {
        content.texts.filter { !$0.isEmpty }.joined(separator: ", ")
    }
}

/// The icon and the texts of a row. The row itself draws the stripes and the selection behind them.
private final class FileRowContent: NSView {
    private static let pictureSize: CGFloat = 16
    private static let gap: CGFloat = 6
    /// The titles of the columns stand this far inside too.
    private static let textInset: CGFloat = 2
    private static let font = NSFont.systemFont(ofSize: NSFont.systemFontSize)
    private static let lineHeight = NSLayoutManager().defaultLineHeight(for: font)

    var texts: [String] = []
    var icon: NSImage?
    var dimmed = false
    /// The row is selected in the active list, so the background is dark in every appearance.
    var onAccentColor = false {
        didSet {
            if onAccentColor != oldValue { needsDisplay = true }
        }
    }

    private weak var tableView: NSTableView?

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
        let rowStart = superview?.frame.minX ?? 0
        for (index, column) in Column.allCases.enumerated() where index < texts.count {
            var cell = tableView.frameOfCell(atColumn: index, row: 0)
            cell.origin.x -= rowStart
            if column == .name {
                let size = Self.pictureSize
                let place = NSRect(
                    x: cell.minX, y: ((bounds.height - size) / 2).rounded(), width: size,
                    height: size)
                icon?.draw(
                    in: place, from: .zero, operation: .sourceOver, fraction: dimmed ? 0.6 : 1,
                    respectFlipped: true, hints: nil)
                cell.origin.x += size + Self.gap
                cell.size.width -= size + Self.gap
            }
            cell.origin.x += Self.textInset
            cell.size.width -= 2 * Self.textInset
            guard cell.width > 0, !texts[index].isEmpty else { continue }
            cell.origin.y = ((bounds.height - Self.lineHeight) / 2).rounded()
            cell.size.height = Self.lineHeight
            (texts[index] as NSString).draw(in: cell, withAttributes: attributes(of: column))
        }
    }

    private func attributes(of column: Column) -> [NSAttributedString.Key: Any] {
        let color: NSColor
        if onAccentColor {
            color = .alternateSelectedControlTextColor
        } else if dimmed || column != .name {
            color = .secondaryLabelColor
        } else {
            color = .labelColor
        }
        return [
            .font: Self.font, .foregroundColor: color,
            .paragraphStyle: Self.paragraphs[column] ?? .default,
        ]
    }

    private static let paragraphs: [Column: NSParagraphStyle] = {
        var styles: [Column: NSParagraphStyle] = [:]
        for column in Column.allCases {
            let style = NSMutableParagraphStyle()
            style.alignment = column == .size ? .right : .left
            // The end of a file name often tells more than its middle.
            style.lineBreakMode = column == .name ? .byTruncatingMiddle : .byTruncatingTail
            styles[column] = style
        }
        return styles
    }()
}
