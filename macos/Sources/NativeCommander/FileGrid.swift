import AppKit

/// The files as pictures with their names below. The table of the list stays behind it and keeps the
/// selection; this only shows it and tells the table what a person selects here.
@MainActor
final class FileGrid: NSObject {
    let view = GridView()
    let scrollView = NSScrollView()
    let layout = GridLayout()
    private unowned let files: FileTable
    /// Where the selection began that a held Shift key extends.
    private var anchor = 0

    /// The side of a picture.
    var side: CGFloat = 96 { didSet { sizeChanged() } }
    var font = NSFont.systemFont(ofSize: NSFont.systemFontSize) { didSet { sizeChanged() } }

    init(files: FileTable) {
        self.files = files
        super.init()
        view.files = files
        view.grid = self
        view.collectionViewLayout = layout
        view.register(GridItem.self, forItemWithIdentifier: GridItem.identifier)
        view.isSelectable = true
        view.allowsMultipleSelection = true
        view.allowsEmptySelection = true
        view.backgroundColors = [Look.now.ground]
        view.dataSource = self
        view.delegate = self
        view.registerForDraggedTypes(FileTable.draggedTypes)
        view.setDraggingSourceOperationMask([.copy, .move, .generic, .link], forLocal: true)
        view.setDraggingSourceOperationMask([.copy, .move, .generic, .link, .delete], forLocal: false)

        scrollView.documentView = view
        scrollView.hasVerticalScroller = true
        scrollView.autohidesScrollers = true
        scrollView.borderType = .noBorder
        sizeChanged()
    }

    func looksChanged() {
        view.backgroundColors = [Look.now.ground]
        refresh()
    }

    private func sizeChanged() {
        layout.cell = NSSize(width: side + 28, height: GridCell.height(side: side, font: font))
        layout.invalidateLayout()
        refresh()
    }

    func place(_ area: NSRect) {
        let isNew = scrollView.frame.width != area.width
        scrollView.frame = area
        if isNew { layout.invalidateLayout() }
    }

    // MARK: Following the table

    /// Other rows, or the same ones in another order.
    func reload() {
        view.reloadData()
        follow()
    }

    /// Shows the selection of the table.
    func follow() {
        let rows = files.tableView.selectedRowIndexes
        let paths = Set(rows.map { IndexPath(item: $0, section: 0) })
        if view.selectionIndexPaths != paths { view.selectionIndexPaths = paths }
        if rows.count <= 1 { anchor = max(0, files.cursorRow) }
    }

    func refresh() {
        for case let item as GridItem in view.visibleItems() {
            if let row = view.indexPath(for: item)?.item { fill(item, row: row) }
        }
    }

    func scroll(to row: Int) {
        view.layoutSubtreeIfNeeded()
        // With the space above the first row and below the last one.
        view.scrollToVisible(layout.place(of: row).insetBy(dx: 0, dy: -GridLayout.margin))
    }

    fileprivate func fill(_ item: GridItem, row: Int) {
        guard let cell = item.view as? GridCell else { return }
        cell.font = font
        cell.side = side
        cell.isEmphasized = view.isEmphasized
        cell.contents = files.contents(ofRow: row)
        cell.picture = files.picture(ofRow: row, side: side, scale: view.window?.backingScaleFactor ?? 2)
        cell.needsDisplay = true
    }

    // MARK: Places

    func row(at point: NSPoint) -> Int? {
        guard let row = layout.item(at: point), row < files.shownCount else { return nil }
        // Between two pictures is nothing.
        let place = layout.place(of: row).insetBy(dx: 6, dy: 2)
        return place.contains(point) ? row : nil
    }

    func namePlace(ofRow row: Int) -> NSRect {
        let cell = layout.place(of: row)
        return GridCell.namePlace(in: cell, side: side)
    }

    func picturePlace(ofRow row: Int) -> NSRect {
        GridCell.picturePlace(in: layout.place(of: row), side: side)
    }

    // MARK: Keys

    /// Moves the selection to another file, or makes it longer.
    func move(_ key: Key) -> Bool {
        guard key.modifiers.isEmpty || key.modifiers == [.shift] else { return false }
        let last = (files.listing?.count ?? 0) - 1
        guard last >= 0 else { return false }
        let from = max(0, files.cursorRow)
        let across = layout.across
        let page = max(1, Int(scrollView.contentView.bounds.height / layout.cell.height)) * across
        let to: Int
        switch key.name {
        case "left": to = from - 1
        case "right": to = from + 1
        case "up": to = from - across < 0 ? from : from - across
        case "down": to = from / across == last / across ? from : from + across
        case "home": to = 0
        case "end": to = last
        case "pageup": to = from - page < 0 ? from % across : from - page
        case "pagedown": to = from + page
        default: return false
        }
        let row = min(max(0, to), last)
        let isLonger = key.modifiers.contains(.shift)
        if !isLonger { anchor = row }
        anchor = min(anchor, last)
        files.choose(rows: isLonger ? IndexSet(min(anchor, row)...max(anchor, row)) : [row], cursor: row)
        scroll(to: row)
        return true
    }

    fileprivate func selectionChanged(last: Int?) {
        if let last, view.selectionIndexPaths.count == 1 { anchor = last }
        files.choose(rows: IndexSet(view.selectionIndexPaths.map(\.item)), cursor: last, tellGrid: false)
    }
}

extension FileGrid: NSCollectionViewDataSource, NSCollectionViewDelegate {
    func collectionView(_ collectionView: NSCollectionView, numberOfItemsInSection section: Int) -> Int {
        files.shownCount
    }

    func collectionView(
        _ collectionView: NSCollectionView, itemForRepresentedObjectAt indexPath: IndexPath
    ) -> NSCollectionViewItem {
        let item = collectionView.makeItem(withIdentifier: GridItem.identifier, for: indexPath)
        if let item = item as? GridItem { fill(item, row: indexPath.item) }
        return item
    }

    // MARK: Selecting

    func collectionView(
        _ collectionView: NSCollectionView, shouldSelectItemsAt indexPaths: Set<IndexPath>
    ) -> Set<IndexPath> {
        // What is only on its way cannot be selected.
        let count = files.listing?.count ?? 0
        return indexPaths.filter { $0.item < count }
    }

    func collectionView(_ collectionView: NSCollectionView, didSelectItemsAt indexPaths: Set<IndexPath>) {
        selectionChanged(last: indexPaths.map(\.item).max())
    }

    func collectionView(_ collectionView: NSCollectionView, didDeselectItemsAt indexPaths: Set<IndexPath>) {
        selectionChanged(last: nil)
    }

    // MARK: Dragging

    func collectionView(_ collectionView: NSCollectionView, pasteboardWriterForItemAt indexPath: IndexPath)
        -> (any NSPasteboardWriting)?
    {
        files.dragged(row: indexPath.item)
    }

    func collectionView(
        _ collectionView: NSCollectionView, draggingSession session: NSDraggingSession,
        willBeginAt screenPoint: NSPoint, forItemsAt indexPaths: Set<IndexPath>
    ) {
        files.holdStill(true)
    }

    func collectionView(
        _ collectionView: NSCollectionView, draggingSession session: NSDraggingSession,
        endedAt screenPoint: NSPoint, dragOperation operation: NSDragOperation
    ) {
        files.dragEnded(operation)
    }

    func collectionView(
        _ collectionView: NSCollectionView, validateDrop draggingInfo: any NSDraggingInfo,
        proposedIndexPath proposedDropIndexPath: AutoreleasingUnsafeMutablePointer<NSIndexPath>,
        dropOperation proposedDropOperation: UnsafeMutablePointer<NSCollectionView.DropOperation>
    ) -> NSDragOperation {
        guard files.canTake else { return [] }
        if let row = folderRow(draggingInfo) {
            proposedDropIndexPath.pointee = NSIndexPath(forItem: row, inSection: 0)
            proposedDropOperation.pointee = .on
            return Drops.operation(for: draggingInfo, into: files.dropFolder(row: row))
        }
        // The layout has no mark for a place between two files, so nothing is shown.
        proposedDropIndexPath.pointee = NSIndexPath(forItem: files.shownCount, inSection: 0)
        proposedDropOperation.pointee = .before
        return Drops.operation(for: draggingInfo, into: files.folder)
    }

    func collectionView(
        _ collectionView: NSCollectionView, acceptDrop draggingInfo: any NSDraggingInfo,
        indexPath: IndexPath, dropOperation: NSCollectionView.DropOperation
    ) -> Bool {
        files.accept(draggingInfo, row: folderRow(draggingInfo) ?? -1)
    }

    private func folderRow(_ info: any NSDraggingInfo) -> Int? {
        let row = row(at: view.convert(info.draggingLocation, from: nil))
        return row.flatMap { files.listing?[$0]?.isFolderLike == true ? $0 : nil }
    }
}

/// Equal cells in rows. Every place is computed from its number, so that 100,000 files cost nothing.
@MainActor
final class GridLayout: NSCollectionViewLayout {
    var cell = NSSize(width: 124, height: 150)
    private var count = 0
    private var preparedWidth: CGFloat = 0

    static let margin: CGFloat = 8

    private var width: CGFloat {
        guard let view = collectionView else { return 0 }
        return view.enclosingScrollView?.contentView.bounds.width ?? view.bounds.width
    }
    /// How many stand beside each other.
    var across: Int { max(1, Int((width - 2 * Self.margin) / cell.width)) }

    override func prepare() {
        super.prepare()
        preparedWidth = width
        count = collectionView.map { $0.numberOfSections > 0 ? $0.numberOfItems(inSection: 0) : 0 } ?? 0
    }

    override var collectionViewContentSize: NSSize {
        let rows = (count + across - 1) / across
        return NSSize(width: width, height: CGFloat(rows) * cell.height + 2 * Self.margin)
    }

    /// The cells share the whole width.
    private var step: CGFloat { max(cell.width, (width - 2 * Self.margin) / CGFloat(across)) }

    func place(of item: Int) -> NSRect {
        NSRect(
            x: Self.margin + CGFloat(item % across) * step,
            y: Self.margin + CGFloat(item / across) * cell.height, width: step, height: cell.height)
    }

    func item(at point: NSPoint) -> Int? {
        let (x, y) = (point.x - Self.margin, point.y - Self.margin)
        guard x >= 0, y >= 0, x < step * CGFloat(across) else { return nil }
        return Int(y / cell.height) * across + Int(x / step)
    }

    override func layoutAttributesForElements(in rect: NSRect) -> [NSCollectionViewLayoutAttributes] {
        guard count > 0 else { return [] }
        let first = max(0, Int((rect.minY - Self.margin) / cell.height)) * across
        let end = min(count, (Int(max(0, rect.maxY - Self.margin) / cell.height) + 1) * across)
        guard first < end else { return [] }
        return (first..<end).map { attributes(of: $0) }
    }

    override func layoutAttributesForItem(at indexPath: IndexPath) -> NSCollectionViewLayoutAttributes? {
        attributes(of: indexPath.item)
    }

    private func attributes(of item: Int) -> NSCollectionViewLayoutAttributes {
        let attributes = NSCollectionViewLayoutAttributes(forItemWith: IndexPath(item: item, section: 0))
        attributes.frame = place(of: item)
        return attributes
    }

    override func shouldInvalidateLayout(forBoundsChange newBounds: NSRect) -> Bool {
        width != preparedWidth
    }
}

/// The view with the keys and clicks that a file manager adds to it.
@MainActor
final class GridView: NSCollectionView {
    fileprivate weak var files: FileTable?
    fileprivate weak var grid: FileGrid?
    private var renameLater: Task<Void, Never>?

    override var acceptsFirstResponder: Bool { true }

    /// Whether this list gets the keys, so that its selection has the color of the system.
    var isEmphasized: Bool { window?.isKeyWindow == true && window?.firstResponder === self }

    override func becomeFirstResponder() -> Bool {
        let done = super.becomeFirstResponder()
        if done { files?.onFocus() }
        // The window says who has the keys only after this has returned.
        DispatchQueue.main.async { [weak self] in self?.grid?.refresh() }
        return done
    }

    override func resignFirstResponder() -> Bool {
        DispatchQueue.main.async { [weak self] in self?.grid?.refresh() }
        return super.resignFirstResponder()
    }

    override func viewWillMove(toWindow new: NSWindow?) {
        super.viewWillMove(toWindow: new)
        let names = [NSWindow.didBecomeKeyNotification, NSWindow.didResignKeyNotification]
        for name in names {
            NotificationCenter.default.removeObserver(self, name: name, object: nil)
            guard let new else { continue }
            NotificationCenter.default.addObserver(
                self, selector: #selector(keysMoved(_:)), name: name, object: new)
        }
    }

    @objc private func keysMoved(_ notification: Notification) { grid?.refresh() }

    override func keyDown(with event: NSEvent) {
        renameLater?.cancel()
        guard let files, let key = Key(event) else {
            super.keyDown(with: event)
            return
        }
        if files.typed(event, key) || grid?.move(key) == true { return }
        super.keyDown(with: event)
    }

    override func mouseDown(with event: NSEvent) {
        renameLater?.cancel()
        guard let files, let grid else { return }
        if files.rename != nil { files.endRename(accept: true) }
        let point = convert(event.locationInWindow, from: nil)
        let row = grid.row(at: point)
        let wasAlone = row != nil && files.tableView.selectedRowIndexes == [row ?? -1]
            && window?.firstResponder === self
        window?.makeFirstResponder(self)
        super.mouseDown(with: event)
        guard let row, Key.isPlain(event) else { return }
        if event.clickCount == 2 {
            if let id = files.listing?[row]?.id { files.onOpen(id) }
        } else if wasAlone, event.clickCount == 1, window?.currentEvent?.type == .leftMouseUp,
            grid.namePlace(ofRow: row).contains(point)
        {
            renameLater = files.renameLater(row: row, in: self)
        }
    }

    override func menu(for event: NSEvent) -> NSMenu? {
        guard let files, let grid else { return nil }
        window?.makeFirstResponder(self)
        let row = grid.row(at: convert(event.locationInWindow, from: nil))
        if let row, !files.tableView.selectedRowIndexes.contains(row) {
            files.choose(rows: [row], cursor: row)
        }
        return files.onMenu(row.map { files.listing?[$0] != nil } ?? false)
    }

    /// Two fingers on the trackpad.
    override func magnify(with event: NSEvent) {
        guard let files else { return }
        files.setTile(files.tile * (1 + event.magnification))
    }

    // MARK: What the menu bar wants. The table behind it knows how.

    override func selectAll(_ sender: Any?) { files?.commands?.run("mark.all") }

    override func supplementalTarget(forAction action: Selector, sender: Any?) -> Any? {
        if let table = files?.tableView, FileTableView.isEdit(action) { return table }
        return super.supplementalTarget(forAction: action, sender: sender)
    }

    override func validRequestor(
        forSendType sendType: NSPasteboard.PasteboardType?,
        returnType: NSPasteboard.PasteboardType?
    ) -> Any? {
        files?.tableView.validRequestor(forSendType: sendType, returnType: returnType)
    }
}

/// One file in the grid.
@MainActor
final class GridItem: NSCollectionViewItem {
    static let identifier = NSUserInterfaceItemIdentifier("file")

    override func loadView() { view = GridCell() }

    override var isSelected: Bool {
        didSet { (view as? GridCell)?.isSelected = isSelected }
    }

    override var highlightState: NSCollectionViewItem.HighlightState {
        didSet {
            guard let cell = view as? GridCell else { return }
            cell.isDropTarget = highlightState == .asDropTarget
            // While the mouse is held it looks as it will be after that.
            switch highlightState {
            case .forSelection: cell.isSelected = true
            case .forDeselection: cell.isSelected = false
            default: cell.isSelected = isSelected
            }
        }
    }
}

/// The picture, the name in up to two lines, the tags, and how much of it is copied.
@MainActor
final class GridCell: NSView {
    var contents = RowContents()
    var picture: Thumbnails.Picture?
    var side: CGFloat = 96
    var font = NSFont.systemFont(ofSize: NSFont.systemFontSize)
    var isSelected = false { didSet { if isSelected != oldValue { needsDisplay = true } } }
    var isEmphasized = false { didSet { if isEmphasized != oldValue { needsDisplay = true } } }
    var isDropTarget = false { didSet { if isDropTarget != oldValue { needsDisplay = true } } }

    private static let top: CGFloat = 8
    private static let gap: CGFloat = 8
    private static let layout = NSLayoutManager()

    private static func lineHeight(_ font: NSFont) -> CGFloat {
        layout.defaultLineHeight(for: font).rounded(.up)
    }

    static func height(side: CGFloat, font: NSFont) -> CGFloat {
        top + side + gap + 2 * lineHeight(font) + 10
    }

    static func picturePlace(in cell: NSRect, side: CGFloat) -> NSRect {
        NSRect(x: (cell.midX - side / 2).rounded(), y: cell.minY + top, width: side, height: side)
    }

    static func namePlace(in cell: NSRect, side: CGFloat) -> NSRect {
        let y = cell.minY + top + side + gap
        return NSRect(x: cell.minX + 6, y: y, width: cell.width - 12, height: cell.maxY - y - 8)
    }

    override var isFlipped: Bool { true }

    override func draw(_ dirtyRect: NSRect) {
        let place = Self.picturePlace(in: bounds, side: side)
        if isSelected || isDropTarget {
            let plate = NSBezierPath(roundedRect: place.insetBy(dx: -6, dy: -5), xRadius: 8, yRadius: 8)
            (Look.now.theme == nil ? .quaternaryLabelColor : Look.now.strongFill).setFill()
            plate.fill()
            if isDropTarget {
                Look.now.accent.setStroke()
                plate.lineWidth = 2
                plate.stroke()
            }
        }
        drawPicture(in: place)
        if let share = contents.share { drawProgress(share, below: place) }
        drawName()
    }

    private func drawPicture(in place: NSRect) {
        guard let picture else { return }
        let size = picture.image.size
        guard size.width > 0, size.height > 0 else { return }
        // Small ones stay small, or they would be nothing but blurred.
        let scale = min(1, side / max(size.width, size.height))
        var frame = NSRect(x: 0, y: 0, width: size.width * scale, height: size.height * scale)
        frame.origin = NSPoint(
            x: (place.midX - frame.width / 2).rounded(), y: (place.midY - frame.height / 2).rounded())
        picture.image.draw(
            in: frame, from: .zero, operation: .sourceOver, fraction: contents.isPale ? 0.5 : 1,
            respectFlipped: true, hints: [.interpolation: NSImageInterpolation.high.rawValue])
        if picture.isContents {
            // A white page would have no edge on a white ground.
            Look.now.line.setStroke()
            NSBezierPath(rect: frame.insetBy(dx: 0.5, dy: 0.5)).stroke()
        }
    }

    private func drawProgress(_ share: Double, below place: NSRect) {
        let track = NSRect(x: place.minX, y: place.maxY - 5, width: place.width, height: 5)
        (Look.now.theme == nil ? .quaternaryLabelColor : Look.now.strongFill).setFill()
        NSBezierPath(roundedRect: track, xRadius: 2.5, yRadius: 2.5).fill()
        var filled = track
        filled.size.width *= min(max(share, 0), 1)
        Look.now.accent.setFill()
        NSBezierPath(roundedRect: filled, xRadius: 2.5, yRadius: 2.5).fill()
    }

    private func drawName() {
        guard let name = contents.texts[.name], !name.isEmpty else { return }
        let place = Self.namePlace(in: bounds, side: side)
        let colors = contents.tags.suffix(3).compactMap(Tags.color)
        let dots = colors.isEmpty ? 0 : 8 + CGFloat(colors.count) * 5
        let width = place.width - 8 - dots
        guard width > 20 else { return }
        let lines = Self.lines(of: name, width: width, font: font)
        let height = Self.lineHeight(font)
        let widest = min(width, lines.map { Self.width(of: $0, font) }.max() ?? 0).rounded(.up)
        let left = (place.midX - (widest + dots) / 2 + dots).rounded()

        let look = Look.now
        var color: NSColor = contents.isBroken ? .systemRed : contents.isPale ? look.second : look.text
        if isSelected {
            (isEmphasized ? look.selection : look.restingSelection).setFill()
            let plate = NSRect(
                x: left - 4, y: place.minY - 1, width: widest + 8, height: height * CGFloat(lines.count) + 2)
            NSBezierPath(roundedRect: plate, xRadius: 4, yRadius: 4).fill()
            if isEmphasized { color = look.onSelection }
        }
        let attributes: [NSAttributedString.Key: Any] = [
            .font: font, .foregroundColor: color, .paragraphStyle: Self.paragraph,
        ]
        for (index, line) in lines.enumerated() {
            (line as NSString).draw(
                in: NSRect(
                    x: left, y: place.minY + CGFloat(index) * height, width: widest + 1, height: height),
                withAttributes: attributes)
        }
        for (index, color) in colors.enumerated() {
            let dot = NSRect(
                x: left - dots + CGFloat(index) * 5, y: place.minY + (height - 9) / 2, width: 9, height: 9)
            color.setFill()
            NSBezierPath(ovalIn: dot).fill()
        }
    }

    private static func width(of text: String, _ font: NSFont) -> CGFloat {
        (text as NSString).size(withAttributes: [.font: font]).width
    }

    /// If two lines are not enough, the middle of the second one is left out.
    static func lines(of name: String, width: CGFloat, font: NSFont) -> [String] {
        guard Self.width(of: name, font) > width else { return [name] }
        let typesetter = CTTypesetterCreateWithAttributedString(
            NSAttributedString(string: name, attributes: [.font: font]))
        let length = CTTypesetterSuggestLineBreak(typesetter, 0, Double(width))
        let all = name as NSString
        guard length > 0, length < all.length else { return [name] }
        return [
            all.substring(to: length).trimmingCharacters(in: .whitespaces), all.substring(from: length),
        ]
    }

    private static let paragraph: NSParagraphStyle = {
        let style = NSMutableParagraphStyle()
        style.alignment = .center
        style.lineBreakMode = .byTruncatingMiddle
        return style
    }()

    // MARK: For people who do not see it

    override func isAccessibilityElement() -> Bool { true }
    override func accessibilityRole() -> NSAccessibility.Role? { .image }
    override func accessibilityLabel() -> String? {
        [Column.name, .kind, .size].compactMap { contents.texts[$0] }.filter { !$0.isEmpty }
            .joined(separator: ", ")
    }
}
