import AppKit
import SwiftUI
import UniformTypeIdentifiers

/// What is different between the two folders: a line for each file, both sides, and what will happen to it.
struct ComparisonTable: NSViewRepresentable {
    let model: ComparisonModel
    // So that a change of them is seen here.
    let comparison: Comparison
    let revision: Int

    init(_ model: ComparisonModel) {
        (self.model, comparison, revision) = (model, model.comparison, model.comparison.revision)
    }

    func makeCoordinator() -> ComparisonList { ComparisonList(model) }
    func makeNSView(context: Context) -> NSScrollView { context.coordinator.scrollView }
    func updateNSView(_ view: NSScrollView, context: Context) { context.coordinator.show(comparison) }
}

@MainActor
final class ComparisonList: NSObject, NSTableViewDataSource, NSTableViewDelegate, NSMenuDelegate {
    enum Part: String, CaseIterable {
        case name, left, wish, right
    }

    let scrollView = NSScrollView()
    let view = ComparisonTableView()
    private let model: ComparisonModel
    private var comparison: Comparison?
    private var revision = -1
    /// Lines that were asked for already, by the first number of their block.
    private var blocks: [Int: [Comparison.Line]] = [:]
    private static let block = 128
    private static let sideWidth: CGFloat = 212

    init(_ model: ComparisonModel) {
        self.model = model
        super.init()
        view.list = self
        for part in Part.allCases {
            let column = NSTableColumn(identifier: .init(part.rawValue))
            switch part {
            case .name:
                column.title = "Name"
                column.minWidth = 160
                column.resizingMask = .autoresizingMask
            case .wish:
                column.title = ""
                column.width = 48
                column.resizingMask = []
            case .left, .right:
                let folder = part == .left ? model.left : model.right
                column.title = shortPath(folder)
                column.headerToolTip = folder
                column.headerCell.alignment = .right
                column.headerCell.lineBreakMode = .byTruncatingHead
                column.width = Self.sideWidth
                column.minWidth = 150
                column.resizingMask = .userResizingMask
            }
            view.addTableColumn(column)
        }
        view.columnAutoresizingStyle = .firstColumnOnlyAutoresizingStyle
        view.style = .inset
        view.rowHeight = 24
        view.usesAlternatingRowBackgroundColors = true
        view.allowsMultipleSelection = true
        view.allowsColumnReordering = false
        view.allowsTypeSelect = false
        view.dataSource = self
        view.delegate = self
        view.setAccessibilityLabel("Differences")
        let menu = NSMenu()
        menu.delegate = self
        view.menu = menu
        scrollView.documentView = view
        scrollView.hasVerticalScroller = true
        scrollView.autohidesScrollers = true
        scrollView.borderType = .noBorder
    }

    func show(_ comparison: Comparison) {
        guard comparison !== self.comparison || comparison.revision != revision else { return }
        let isOther = comparison !== self.comparison
        (self.comparison, revision) = (comparison, comparison.revision)
        blocks = [:]
        let (count, chosen) = (comparison.count, view.selectedRowIndexes)
        if isOther || count != view.numberOfRows {
            view.reloadData()
            guard count > 0 else { return }
            let kept = chosen.filteredIndexSet { $0 < count }
            view.selectRowIndexes(kept.isEmpty ? [0] : kept, byExtendingSelection: false)
        } else {
            // Those that are not visible ask again when they come.
            view.enumerateAvailableRowViews { rowView, row in
                for part in 0..<Part.allCases.count {
                    guard let cell = rowView.view(atColumn: part) as? ComparisonCell else { continue }
                    cell.line = self.line(row)
                }
            }
        }
    }

    func line(_ row: Int) -> Comparison.Line? {
        let start = row / Self.block * Self.block
        let lines: [Comparison.Line]
        if let known = blocks[start] {
            lines = known
        } else {
            lines = comparison?.lines(from: start, count: Self.block) ?? []
            blocks[start] = lines
        }
        return row - start < lines.count ? lines[row - start] : nil
    }

    // MARK: The table

    func numberOfRows(in tableView: NSTableView) -> Int { comparison?.count ?? 0 }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        guard let id = tableColumn?.identifier, let part = Part(rawValue: id.rawValue) else { return nil }
        let cell =
            tableView.makeView(withIdentifier: id, owner: nil) as? ComparisonCell ?? ComparisonCell(part, id)
        cell.line = line(row)
        return cell
    }

    // MARK: What to do with the chosen lines

    func wish(_ wish: Comparison.Wish, _ rows: IndexSet? = nil) {
        guard let comparison else { return }
        comparison.wish(rows ?? view.selectedRowIndexes, wish)
        show(comparison)
    }

    /// The next wish of this line, and the same for all others if it is chosen together with them.
    func wishNext(_ row: Int) {
        guard let comparison, row >= 0, row < comparison.count else { return }
        comparison.wishNext(row)
        show(comparison)
        let chosen = view.selectedRowIndexes
        if chosen.count > 1, chosen.contains(row), let now = line(row) { wish(now.wish) }
    }

    /// Deletes on the side on which it is, if it is only on one.
    func wishAway() {
        guard let comparison, let first = view.selectedRowIndexes.first,
            let last = view.selectedRowIndexes.last
        else { return }
        var (left, right) = (IndexSet(), IndexSet())
        for (index, line) in comparison.lines(from: first, count: last - first + 1).enumerated()
        where view.selectedRowIndexes.contains(first + index) {
            if line.difference == .onlyLeft { left.insert(first + index) }
            if line.difference == .onlyRight { right.insert(first + index) }
        }
        comparison.wish(left, .deleteLeft)
        comparison.wish(right, .deleteRight)
        show(comparison)
    }

    func menuNeedsUpdate(_ menu: NSMenu) {
        menu.removeAllItems()
        let row = view.clickedRow
        guard row >= 0, let line = line(row) else { return }
        let chosen = view.selectedRowIndexes
        let rows = chosen.contains(row) ? chosen : [row]
        let isAlone = rows.count == 1
        let entry = { (title: String, symbol: String, wish: Comparison.Wish) in
            let item = ActionItem(title) { [weak self] in self?.wish(wish, rows) }
            if #available(macOS 26, *) {
                item.image = NSImage(systemSymbolName: symbol, accessibilityDescription: nil)
            }
            menu.addItem(item)
        }
        if !isAlone || line.left.isThere { entry("Copy to the Right", "arrow.right", .toRight) }
        if !isAlone || line.right.isThere { entry("Copy to the Left", "arrow.left", .toLeft) }
        entry("Do Nothing", "minus", .nothing)
        menu.addItem(.separator())
        if !isAlone || line.left.isThere { entry("Delete on the Left", "trash", .deleteLeft) }
        if !isAlone || line.right.isThere { entry("Delete on the Right", "trash", .deleteRight) }
        guard isAlone else { return }
        menu.addItem(.separator())
        if line.left.isThere {
            menu.addItem(ActionItem("Show in the Left Pane") { [model] in model.show(.left, line.below) })
        }
        if line.right.isThere {
            menu.addItem(ActionItem("Show in the Right Pane") { [model] in model.show(.right, line.below) })
        }
    }
}

final class ComparisonTableView: NSTableView {
    fileprivate weak var list: ComparisonList?

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        // The keys of the lists are what somebody needs here first.
        DispatchQueue.main.async { [weak self] in
            guard let self else { return }
            window?.makeFirstResponder(self)
        }
    }

    override func keyDown(with event: NSEvent) {
        guard let list, let key = Key(event) else { return super.keyDown(with: event) }
        let last = numberOfRows - 1
        switch key.text {
        case "right": list.wish(.toRight)
        case "left": list.wish(.toLeft)
        case "0": list.wish(.nothing)
        case "space": list.wishNext(selectedRow)
        case "delete", "forwarddelete", "f8", "cmd+delete": list.wishAway()
        case "home" where last >= 0: choose(0...0)
        case "end" where last >= 0: choose(last...last)
        case "shift+home" where last >= 0: choose(0...max(0, selectedRow), show: 0)
        case "shift+end" where last >= 0: choose(max(0, selectedRowIndexes.first ?? 0)...last, show: last)
        // The sheet has buttons for these.
        case "return", "enter", "escape": nextResponder?.keyDown(with: event)
        default: super.keyDown(with: event)
        }
    }

    private func choose(_ rows: ClosedRange<Int>, show row: Int? = nil) {
        selectRowIndexes(IndexSet(integersIn: rows), byExtendingSelection: false)
        scrollRowToVisible(row ?? rows.lowerBound)
    }

    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        guard window?.firstResponder === self, Key(event)?.text == "cmd+a" else {
            return super.performKeyEquivalent(with: event)
        }
        selectAll(nil)
        return true
    }

    override func mouseDown(with event: NSEvent) {
        let point = convert(event.locationInWindow, from: nil)
        let (row, column) = (row(at: point), column(at: point))
        let isWish = column >= 0 && tableColumns[column].identifier.rawValue == "wish"
        guard row >= 0, isWish else { return super.mouseDown(with: event) }
        window?.makeFirstResponder(self)
        if !selectedRowIndexes.contains(row) {
            selectRowIndexes([row], byExtendingSelection: false)
        }
        list?.wishNext(row)
    }
}

/// One part of a line, drawn as a whole.
private final class ComparisonCell: NSTableCellView {
    private let part: ComparisonList.Part
    var line: Comparison.Line? {
        didSet {
            needsDisplay = true
            setAccessibilityLabel(words)
        }
    }

    override var backgroundStyle: NSView.BackgroundStyle { didSet { needsDisplay = true } }
    override var isFlipped: Bool { true }

    init(_ part: ComparisonList.Part, _ id: NSUserInterfaceItemIdentifier) {
        self.part = part
        super.init(frame: .zero)
        identifier = id
        setAccessibilityElement(true)
        setAccessibilityRole(.staticText)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("cells are made in code")
    }

    private static let sizeWidth: CGFloat = 70

    private var isStrong: Bool { backgroundStyle == .emphasized }
    private var first: NSColor { isStrong ? .alternateSelectedControlTextColor : .labelColor }
    private var second: NSColor {
        isStrong ? .alternateSelectedControlTextColor.withAlphaComponent(0.75) : .secondaryLabelColor
    }

    override func draw(_ dirtyRect: NSRect) {
        guard let line else { return }
        switch part {
        case .name: drawName(line)
        case .left: draw(line, .left)
        case .right: draw(line, .right)
        case .wish: drawWish(line)
        }
    }

    private func write(
        _ text: String, in place: NSRect, _ color: NSColor, _ font: NSFont, isRight: Bool = false,
        cut: NSLineBreakMode = .byTruncatingMiddle, isGone: Bool = false
    ) {
        let style = NSMutableParagraphStyle()
        style.lineBreakMode = cut
        style.alignment = isRight ? .right : .left
        let height = ceil(font.ascender - font.descender)
        (text as NSString).draw(
            with: NSRect(x: place.minX, y: (bounds.height - height) / 2, width: place.width, height: height),
            options: [.usesLineFragmentOrigin, .truncatesLastVisibleLine],
            attributes: [
                .font: font, .foregroundColor: color, .paragraphStyle: style,
                .strikethroughStyle: isGone ? NSUnderlineStyle.single.rawValue : 0,
            ])
    }

    private func drawName(_ line: Comparison.Line) {
        let name = nameOf(line.below)
        let ending = (name as NSString).pathExtension
        let icon =
            line.isFolder
            ? NSWorkspace.shared.icon(for: .folder)
            : NSWorkspace.shared.icon(for: UTType(filenameExtension: ending) ?? .data)
        icon.draw(in: NSRect(x: 2, y: (bounds.height - 16) / 2, width: 16, height: 16))
        let font = NSFont.systemFont(ofSize: NSFont.systemFontSize)
        var room = NSRect(x: 24, y: 0, width: max(0, bounds.width - 28), height: bounds.height)
        // The folders before the name pale, and they are cut off before the name is.
        let before = String(line.below.dropLast(name.count))
        if !before.isEmpty {
            let width = ceil((name as NSString).size(withAttributes: [.font: font]).width)
            let most = max(room.width / 3, room.width - width - 2)
            let wanted = min(most, ceil((before as NSString).size(withAttributes: [.font: font]).width))
            write(
                before, in: NSRect(x: room.minX, y: 0, width: wanted, height: 0), second, font,
                cut: .byTruncatingHead)
            room = NSRect(x: room.minX + wanted, y: 0, width: max(0, room.width - wanted), height: 0)
        }
        write(name, in: room, first, font)
        let files = max(line.left.files, line.right.files)
        guard line.isFolder, files > 0 else { return }
        let used = ceil((name as NSString).size(withAttributes: [.font: font]).width) + 10
        guard room.width - used > 40 else { return }
        write(
            Texts.files(files), in: NSRect(x: room.minX + used, y: 0, width: room.width - used, height: 0),
            second, .systemFont(ofSize: NSFont.smallSystemFontSize))
    }

    /// What will be gone is struck out, and the newer one a little stronger.
    private func draw(_ line: Comparison.Line, _ hand: Comparison.Hand) {
        let (one, two) = (line.side(hand), line.side(hand == .left ? .right : .left))
        let size = NSFont.smallSystemFontSize
        let room = NSRect(x: 2, y: 0, width: bounds.width - 6, height: 0)
        guard one.isThere else {
            write("–", in: room, second, .systemFont(ofSize: size), isRight: true)
            return
        }
        let isDeleted = line.wish == (hand == .left ? .deleteLeft : .deleteRight)
        let isGone = isDeleted || (two.isThere && line.wish == (hand == .left ? .toLeft : .toRight))
        let isNewer = two.isThere && one.modified > two.modified
        let color = isDeleted && !isStrong ? NSColor.systemRed : isNewer && !isGone ? first : second
        let font = NSFont.monospacedDigitSystemFont(ofSize: size, weight: isNewer ? .medium : .regular)
        write(
            Texts.size(one.size), in: NSRect(x: 2, y: 0, width: Self.sizeWidth, height: 0), color, font,
            isRight: true, isGone: isGone)
        write(
            one.modified.formatted(date: .numeric, time: .shortened),
            in: NSRect(x: 2 + Self.sizeWidth, y: 0, width: max(0, room.width - Self.sizeWidth), height: 0),
            color, font, isRight: true, cut: .byTruncatingTail, isGone: isGone)
    }

    private func drawWish(_ line: Comparison.Line) {
        let chip = NSRect(x: bounds.midX - 19, y: (bounds.height - 18) / 2, width: 38, height: 18)
        let symbol: String
        let color: NSColor
        switch line.wish {
        case .toRight: (symbol, color) = ("arrow.right", .controlAccentColor)
        case .toLeft: (symbol, color) = ("arrow.left", .controlAccentColor)
        case .deleteLeft, .deleteRight: (symbol, color) = ("trash", .systemRed)
        case .nothing: (symbol, color) = ("", .tertiaryLabelColor)
        }
        let ground = isStrong ? NSColor.white.withAlphaComponent(0.25) : color.withAlphaComponent(0.18)
        (symbol.isEmpty && !isStrong ? NSColor.quaternaryLabelColor.withAlphaComponent(0.08) : ground).setFill()
        NSBezierPath(roundedRect: chip, xRadius: 5, yRadius: 5).fill()
        guard symbol.isEmpty else {
            let ink = isStrong ? NSColor.alternateSelectedControlTextColor : color
            let look = NSImage.SymbolConfiguration(pointSize: 11, weight: .semibold)
                .applying(.init(paletteColors: [ink]))
            let image = NSImage(systemSymbolName: symbol, accessibilityDescription: nil)?
                .withSymbolConfiguration(look)
            guard let image else { return }
            image.draw(
                in: NSRect(
                    x: chip.midX - image.size.width / 2, y: chip.midY - image.size.height / 2,
                    width: image.size.width, height: image.size.height),
                from: .zero, operation: .sourceOver, fraction: 1, respectFlipped: true, hints: nil)
            return
        }
        let sign =
            if line.isOpen {
                "…"
            } else if line.difference == .same {
                "="
            } else if line.difference == .unreadable {
                "?"
            } else {
                line.left.isThere && line.right.isThere ? "≠" : "·"
            }
        let isUnreadable = line.difference == .unreadable && !isStrong
        let font = NSFont.systemFont(ofSize: 12, weight: .medium)
        let width = ceil((sign as NSString).size(withAttributes: [.font: font]).width)
        write(
            sign, in: NSRect(x: chip.midX - width / 2, y: 0, width: width + 2, height: 0),
            isUnreadable ? .systemOrange : second, font, cut: .byClipping)
    }

    // MARK: For VoiceOver

    private var words: String {
        guard let line else { return "" }
        func about(_ side: Comparison.Side) -> String {
            guard side.isThere else { return "not there" }
            return "\(Texts.size(side.size)), \(side.modified.formatted(date: .abbreviated, time: .shortened))"
        }
        switch part {
        case .name: return line.below
        case .left: return "Left: " + about(line.left)
        case .right: return "Right: " + about(line.right)
        case .wish:
            switch line.wish {
            case .nothing: return "Nothing will happen"
            case .toRight: return "Will be copied to the right"
            case .toLeft: return "Will be copied to the left"
            case .deleteLeft: return "Will be deleted on the left"
            case .deleteRight: return "Will be deleted on the right"
            }
        }
    }
}
