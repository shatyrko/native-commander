import AppKit

/// The files of the Drop Zone, one below the other in their sections. They can be dragged in and out and put
/// in another order.
@MainActor
final class ShelfView: NSView {
    /// A title of a section, or a file.
    struct Line: Equatable {
        var section: Int
        /// Nothing for the title.
        var index: Int?
        var path = ""
    }

    private let shelf: Shelf
    private let icons: FileIcons
    let table = ShelfTable()
    private let scroll = NSScrollView()
    private let hint = NSTextField(wrappingLabelWithString: "Drag files here to take them along")
    private(set) var lines: [Line] = []
    private var isRebuilding = false

    var onOpen: (String) -> Void = { _ in }
    /// The file under the cursor, or all that are selected, in Quick Look.
    var onLook: () -> Void = {}
    var onKeysReturned: () -> Void = {}
    /// The keys go here, or somewhere else again.
    var onKeys: (Bool) -> Void = { _ in }
    var onSelection: () -> Void = {}
    var onRemove: ([String]) -> Void = { _ in }
    var onClipboard: ([String], _ cut: Bool) -> Void = { _, _ in }
    var onTransfer: (_ moving: Bool) -> Void = { _ in }
    var onMenu: () -> NSMenu? = { nil }
    var onSectionMenu: (Int) -> NSMenu? = { _ in nil }

    private static let itemHeight: CGFloat = 28
    private static let titleHeight: CGFloat = 26
    private static let side = 20

    init(shelf: Shelf, icons: FileIcons) {
        (self.shelf, self.icons) = (shelf, icons)
        super.init(frame: NSRect(x: 0, y: 0, width: 260, height: 300))
        let column = NSTableColumn(identifier: .init("file"))
        column.resizingMask = .autoresizingMask
        table.addTableColumn(column)
        table.columnAutoresizingStyle = .uniformColumnAutoresizingStyle
        table.headerView = nil
        table.style = .inset
        table.backgroundColor = .clear
        table.allowsMultipleSelection = true
        table.allowsEmptySelection = true
        table.intercellSpacing = .zero
        table.dataSource = self
        table.delegate = self
        table.target = self
        table.action = #selector(clicked(_:))
        table.doubleAction = #selector(doubleClicked(_:))
        table.shelfView = self
        table.registerForDraggedTypes(Drops.types)
        table.setDraggingSourceOperationMask([.copy, .move, .generic, .link], forLocal: true)
        // Another program gets a copy or the path. The file itself stays where it is.
        table.setDraggingSourceOperationMask([.copy, .link], forLocal: false)
        table.setAccessibilityLabel("Drop Zone")
        scroll.documentView = table
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.drawsBackground = false
        scroll.automaticallyAdjustsContentInsets = false
        hint.alignment = .center
        hint.textColor = .secondaryLabelColor
        hint.font = .systemFont(ofSize: NSFont.systemFontSize)
        addSubview(scroll)
        addSubview(hint)
        rebuild()
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    override var isFlipped: Bool { true }

    override func layout() {
        super.layout()
        scroll.frame = bounds
        let width = max(0, bounds.width - 32)
        let height = hint.sizeThatFits(NSSize(width: width, height: .greatestFiniteMagnitude)).height
        let top = contentHeight
        hint.frame = NSRect(
            x: 16, y: top + max(8, (bounds.height - top - height) / 2), width: width, height: height)
    }

    // MARK: What is in it

    func rebuild() {
        let (selected, cursor) = (Set(chosen), self.cursor)
        let sections = shelf.sections
        let isTitled = sections.count > 1 || sections.first?.name.isEmpty == false
        lines = []
        for (number, section) in sections.enumerated() {
            if isTitled { lines.append(Line(section: number)) }
            guard !section.isFolded else { continue }
            for (index, path) in section.paths.enumerated() {
                lines.append(Line(section: number, index: index, path: path))
            }
        }
        isRebuilding = true
        table.reloadData()
        select(rows: IndexSet(lines.indices.filter { lines[$0].index != nil && selected.contains(lines[$0].path) }))
        table.cursorPath = cursor
        isRebuilding = false
        hint.isHidden = shelf.count > 0
        needsLayout = true
    }

    /// The disk says something new about the files, or there is a picture of one.
    func refreshRows() {
        let shown = table.rows(in: table.visibleRect)
        guard let range = Range(shown), !range.isEmpty else { return }
        for row in range where lines.indices.contains(row) {
            guard let cell = table.view(atColumn: 0, row: row, makeIfNecessary: false) as? ShelfCell else { continue }
            fill(cell, row)
        }
    }

    /// Everything, also what does not fit into the window.
    var contentHeight: CGFloat {
        lines.isEmpty ? 0 : table.rect(ofRow: lines.count - 1).maxY + table.rect(ofRow: 0).minY
    }

    // MARK: The selection

    var cursor: String? {
        if let path = table.cursorPath, chosen.contains(path) { return path }
        return chosen.first
    }
    var chosen: [String] {
        table.selectedRowIndexes.filter { lines.indices.contains($0) && lines[$0].index != nil }.map { lines[$0].path }
    }
    /// The selected files, or without a selection all of them.
    var chosenOrAll: [String] { chosen.isEmpty ? shelf.paths : chosen }
    var visible: [String] { lines.filter { $0.index != nil }.map(\.path) }
    var hasKeys: Bool { table.window?.firstResponder === table }

    func row(of path: String) -> Int? { lines.firstIndex { $0.index != nil && $0.path == path } }

    func select(_ paths: [String]) {
        let rows = paths.compactMap(row(of:))
        table.cursorPath = paths.last
        select(rows: IndexSet(rows))
        if let last = rows.last { table.scrollRowToVisible(last) }
    }

    private func select(rows: IndexSet) { table.selectRowIndexes(rows, byExtendingSelection: false) }

    func takeKeys() {
        window?.makeFirstResponder(table)
        if chosen.isEmpty, let first = visible.first { select([first]) }
    }

    /// Where Quick Look comes from.
    var cursorIconOnScreen: NSRect? {
        guard let window = table.window, let row = cursor.flatMap(row(of:)),
            let cell = table.view(atColumn: 0, row: row, makeIfNecessary: false) as? ShelfCell
        else { return nil }
        return window.convertToScreen(cell.convert(cell.picture.frame, to: nil))
    }

    // MARK: Keys and clicks

    fileprivate func pressed(_ key: Key) -> Bool {
        switch key.text {
        case "opt+up", "opt+down":
            let paths = chosen
            shelf.shift(paths, up: key.name == "up")
            if let row = (key.name == "up" ? paths.first : paths.last).flatMap(row(of:)) {
                table.scrollRowToVisible(row)
            }
        case "return", "enter", "cmd+o", "cmd+down": if let cursor { onOpen(cursor) }
        case "space", "cmd+y", "f3": if cursor != nil { onLook() }
        case "f5": onTransfer(false)
        case "f6": onTransfer(true)
        case "escape", "tab", "shift+tab": onKeysReturned()
        case "f8": removeChosen()
        // However it is held: here this key never means the files themselves.
        case _ where key.name == "delete" || key.name == "forwarddelete": removeChosen()
        default: return false
        }
        return true
    }

    /// Takes them off, and the cursor goes to what comes after them.
    func removeChosen() {
        let gone = chosen
        guard !gone.isEmpty else { return }
        let last = gone.last.flatMap(row(of:)) ?? 0
        let next =
            lines[last...].first { $0.index != nil && !gone.contains($0.path) }
            ?? lines[..<last].last { $0.index != nil && !gone.contains($0.path) }
        onRemove(gone)
        select(next.map { [$0.path] } ?? [])
    }

    @objc private func clicked(_ sender: Any?) { click(row: table.clickedRow) }

    /// On a title, which folds its section or shows it again.
    func click(row: Int) {
        guard lines.indices.contains(row), lines[row].index == nil else { return }
        let section = lines[row].section
        shelf.fold(section: section, !shelf.sections[section].isFolded)
    }

    @objc private func doubleClicked(_ sender: Any?) {
        guard lines.indices.contains(table.clickedRow), lines[table.clickedRow].index != nil else { return }
        onOpen(lines[table.clickedRow].path)
    }

    fileprivate func menu(row: Int) -> NSMenu? {
        guard lines.indices.contains(row) else {
            table.deselectAll(nil)
            return onMenu()
        }
        if lines[row].index == nil { return onSectionMenu(lines[row].section) }
        if !table.selectedRowIndexes.contains(row) { select([lines[row].path]) }
        return onMenu()
    }

    fileprivate func toClipboard(cut: Bool) {
        if !chosen.isEmpty { onClipboard(chosen, cut) }
    }

    fileprivate func fromClipboard() {
        guard !Clipboard.hasPacked else { return }
        shelf.put(Clipboard.paths)
    }

    // MARK: Dropping

    /// Between two items, by which half of an item the pointer is over, and the row above which the mark
    /// stands.
    func spot(at y: CGFloat) -> (spot: Shelf.Spot, row: Int) {
        guard !lines.isEmpty else { return (Shelf.Spot(), 0) }
        let under = table.row(at: NSPoint(x: table.bounds.midX, y: y))
        let row = under >= 0 ? under : y < table.rect(ofRow: 0).midY ? 0 : lines.count - 1
        let line = lines[row]
        guard let index = line.index else {
            let isFolded = shelf.sections[line.section].isFolded
            return (Shelf.Spot(section: line.section, index: isFolded ? nil : 0), row + 1)
        }
        let isBelow = y > table.rect(ofRow: row).midY
        return (Shelf.Spot(section: line.section, index: index + (isBelow ? 1 : 0)), row + (isBelow ? 1 : 0))
    }

    private func spot(_ info: any NSDraggingInfo) -> (spot: Shelf.Spot, row: Int) {
        spot(at: table.convert(info.draggingLocation, from: nil).y)
    }
}

extension ShelfView: NSTableViewDataSource, NSTableViewDelegate {
    func numberOfRows(in tableView: NSTableView) -> Int { lines.count }

    func tableView(_ tableView: NSTableView, heightOfRow row: Int) -> CGFloat {
        lines.indices.contains(row) && lines[row].index == nil ? Self.titleHeight : Self.itemHeight
    }

    func tableView(_ tableView: NSTableView, shouldSelectRow row: Int) -> Bool {
        lines.indices.contains(row) && lines[row].index != nil
    }

    func tableViewSelectionDidChange(_ notification: Notification) {
        guard !isRebuilding else { return }
        onSelection()
    }

    func tableView(_ tableView: NSTableView, typeSelectStringFor tableColumn: NSTableColumn?, row: Int) -> String? {
        lines.indices.contains(row) && lines[row].index != nil ? nameOf(lines[row].path) : nil
    }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        guard lines.indices.contains(row) else { return nil }
        let cell = tableView.makeView(withIdentifier: ShelfCell.name, owner: nil) as? ShelfCell ?? ShelfCell()
        fill(cell, row)
        return cell
    }

    private func fill(_ cell: ShelfCell, _ row: Int) {
        let line = lines[row]
        guard line.index != nil else {
            let section = shelf.sections[line.section]
            cell.show(
                title: shelf.name(of: line.section), count: section.paths.count, isFolded: section.isFolded)
            return
        }
        let (name, fact) = (nameOf(line.path), shelf.fact(line.path))
        let isGone = fact.isKnown && !fact.exists
        let note = isGone ? "Not Found" : fact.isKnown && !fact.isFolder ? Texts.size(fact.size) : ""
        cell.show(name: name, note: note, image: image(of: line.path, name, fact), isGone: isGone)
        cell.toolTip = shortPath(line.path)
    }

    private func image(of path: String, _ name: String, _ fact: Shelf.Fact) -> NSImage? {
        // Folders look all the same, but programs are folders as well.
        if fact.exists, !fact.isFolder || !nameParts(name).ending.isEmpty {
            let wish = Thumbnails.Wish(
                path: path, stamp: "\(fact.size) \(fact.modified)",
                side: Thumbnails.side(for: CGFloat(Self.side)), scale: window?.backingScaleFactor ?? 2)
            if let picture = icons.thumbnails.find(wish) { return picture.image }
        }
        return icons.icon(named: name, isFolder: fact.isFolder)
    }

    // MARK: Dragging

    func tableView(_ tableView: NSTableView, pasteboardWriterForRow row: Int) -> (any NSPasteboardWriting)? {
        guard lines.indices.contains(row), lines[row].index != nil else { return nil }
        return Self.dragged(lines[row].path)
    }

    static func dragged(_ path: String) -> NSPasteboardItem {
        let item = NSPasteboardItem()
        item.setString(URL(fileURLWithPath: path).absoluteString, forType: .fileURL)
        item.setString("1", forType: Drops.shelfType)
        return item
    }

    func tableView(
        _ tableView: NSTableView, validateDrop info: any NSDraggingInfo, proposedRow row: Int,
        proposedDropOperation operation: NSTableView.DropOperation
    ) -> NSDragOperation {
        guard Drops.canBeKept(info) else { return [] }
        tableView.setDropRow(spot(info).row, dropOperation: .above)
        // Only another order.
        if Drops.isFromShelf(info), info.draggingSourceOperationMask.contains(.move) { return .move }
        return Drops.operationForKeeping(info)
    }

    func tableView(
        _ tableView: NSTableView, acceptDrop info: any NSDraggingInfo, row: Int,
        dropOperation: NSTableView.DropOperation
    ) -> Bool {
        let (paths, spot) = (Drops.paths(info), spot(info).spot)
        Drops.onHover(nil)
        guard !paths.isEmpty else { return false }
        DispatchQueue.main.async { [weak self] in
            self?.shelf.put(paths, at: spot)
            self?.select(paths)
        }
        return true
    }
}

/// The table with the keys of the Drop Zone.
@MainActor
final class ShelfTable: NSTableView {
    fileprivate weak var shelfView: ShelfView?
    /// The file that was selected last.
    fileprivate(set) var cursorPath: String?

    override func becomeFirstResponder() -> Bool {
        let taken = super.becomeFirstResponder()
        if taken { shelfView?.onKeys(true) }
        return taken
    }

    override func resignFirstResponder() -> Bool {
        let given = super.resignFirstResponder()
        if given { shelfView?.onKeys(false) }
        return given
    }

    override func keyDown(with event: NSEvent) {
        if let key = Key(event), shelfView?.pressed(key) == true { return }
        cursorPath = nil
        super.keyDown(with: event)
    }

    /// Without this the menu bar would do it with the files in the pane.
    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        if window?.firstResponder === self, let key = Key(event), key.worksEverywhere,
            shelfView?.pressed(key) == true
        {
            return true
        }
        return super.performKeyEquivalent(with: event)
    }

    override func mouseDown(with event: NSEvent) {
        cursorPath = nil
        super.mouseDown(with: event)
    }

    override func selectAll(_ sender: Any?) {
        guard let lines = shelfView?.lines else { return }
        selectRowIndexes(IndexSet(lines.indices.filter { lines[$0].index != nil }), byExtendingSelection: false)
    }

    @objc func copy(_ sender: Any?) { shelfView?.toClipboard(cut: false) }
    @objc func cut(_ sender: Any?) { shelfView?.toClipboard(cut: true) }
    @objc func paste(_ sender: Any?) { shelfView?.fromClipboard() }

    override func validateUserInterfaceItem(_ item: any NSValidatedUserInterfaceItem) -> Bool {
        switch item.action {
        case #selector(copy(_:)), #selector(cut(_:)): shelfView?.chosen.isEmpty == false
        case #selector(paste(_:)): Clipboard.hasFiles && !Clipboard.hasPacked
        default: super.validateUserInterfaceItem(item)
        }
    }

    override func menu(for event: NSEvent) -> NSMenu? {
        shelfView?.menu(row: row(at: convert(event.locationInWindow, from: nil)))
    }
}

/// A file with its picture and size, or the title of a section with an arrow and the number of its files.
private final class ShelfCell: NSTableCellView {
    static let name = NSUserInterfaceItemIdentifier("shelf")

    let picture = NSImageView()
    private let name = NSTextField(labelWithString: "")
    private let note = NSTextField(labelWithString: "")
    private var isTitle = false
    private var isGone = false

    init() {
        super.init(frame: .zero)
        identifier = Self.name
        name.lineBreakMode = .byTruncatingMiddle
        note.alignment = .right
        picture.imageScaling = .scaleProportionallyUpOrDown
        for view in [picture, name, note] { addSubview(view) }
        textField = name
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    func show(name text: String, note: String, image: NSImage?, isGone: Bool) {
        (isTitle, self.isGone) = (false, isGone)
        name.stringValue = text
        name.font = .systemFont(ofSize: NSFont.systemFontSize)
        self.note.stringValue = note
        picture.image = image
        picture.symbolConfiguration = nil
        picture.contentTintColor = nil
        picture.alphaValue = isGone ? 0.5 : 1
        setAccessibilityLabel([text, note].filter { !$0.isEmpty }.joined(separator: ", "))
        updateColors()
    }

    func show(title: String, count: Int, isFolded: Bool) {
        (isTitle, isGone) = (true, false)
        name.stringValue = title
        name.font = .systemFont(ofSize: NSFont.smallSystemFontSize, weight: .semibold)
        note.stringValue = Texts.count(count)
        picture.image = NSImage(
            systemSymbolName: isFolded ? "chevron.right" : "chevron.down",
            accessibilityDescription: isFolded ? "Closed" : "Open")
        picture.symbolConfiguration = .init(pointSize: 10, weight: .semibold)
        picture.contentTintColor = .secondaryLabelColor
        picture.alphaValue = 1
        toolTip = nil
        setAccessibilityLabel("\(title), \(Texts.items(count))")
        updateColors()
    }

    override var backgroundStyle: NSView.BackgroundStyle { didSet { updateColors() } }

    private func updateColors() {
        let isStrong = backgroundStyle == .emphasized
        name.textColor = isStrong ? .alternateSelectedControlTextColor : isTitle ? .secondaryLabelColor : .labelColor
        note.textColor = isStrong ? .alternateSelectedControlTextColor : isGone ? .systemRed : .secondaryLabelColor
        note.font = .monospacedDigitSystemFont(ofSize: NSFont.smallSystemFontSize, weight: .regular)
        name.alphaValue = isGone ? 0.6 : 1
        needsLayout = true
    }

    override func layout() {
        super.layout()
        let side: CGFloat = isTitle ? 12 : 20
        picture.frame = NSRect(x: 2, y: (bounds.height - side) / 2, width: side, height: side)
        let noteSize = note.fittingSize
        note.frame = NSRect(
            x: bounds.width - noteSize.width - 2, y: (bounds.height - noteSize.height) / 2, width: noteSize.width,
            height: noteSize.height)
        let left = picture.frame.maxX + 6
        let height = name.fittingSize.height
        name.frame = NSRect(
            x: left, y: (bounds.height - height) / 2, width: max(0, note.frame.minX - left - 6), height: height)
    }
}
