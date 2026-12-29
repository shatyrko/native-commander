import AppKit
import CNativeCommander

enum Column: String, CaseIterable, Codable {
    case name, size, modified, kind

    var title: String {
        switch self {
        case .name: "Name"
        case .size: "Size"
        case .modified: "Date Modified"
        case .kind: "Kind"
        }
    }

    var sortKey: NcSortKey {
        switch self {
        case .name: NC_SORT_NAME
        case .size: NC_SORT_SIZE
        case .modified: NC_SORT_MODIFIED
        case .kind: NC_SORT_KIND
        }
    }

    var width: CGFloat {
        switch self {
        case .name: 280
        case .size: 76
        case .modified: 150
        case .kind: 120
        }
    }

    var identifier: NSUserInterfaceItemIdentifier { .init(rawValue) }
}

/// Shows a listing in a table. It holds no rows: each one is fetched from the core when the table
/// asks for its view, and the table asks only for the rows on the screen.
///
/// The selection of the table and the marks of the core are the same thing here. A selection is kept as row
/// numbers by the table, so after every change of the rows it is made again from the marks.
@MainActor
final class FileTable: NSObject {
    let tableView = FileTableView()
    let scrollView = NSScrollView()
    let icons: FileIcons

    private(set) var listing: Listing?
    private(set) var folder = "/"
    private(set) var lastSortMilliseconds: Double?
    private(set) var lastFilterMilliseconds: Double?

    /// Called after the rows or the selection have changed.
    var onChange: () -> Void = {}
    var onFocus: () -> Void = {}
    var onOpen: (UInt32) -> Void = { _ in }
    var onOpenInside: (UInt32) -> Void = { _ in }
    var onSort: () -> Void = {}
    var onColumns: () -> Void = {}
    /// The program has not taken this key. True if somebody else did.
    var onKey: (NSEvent) -> Bool = { _ in false }
    var onMenu: (Bool) -> NSMenu? = { _ in nil }
    var onRename: (String, String) -> Void = { _, _ in }
    /// Files, the folder they were dropped on, and whether they move.
    var onDrop: ([String], String, Bool) -> Void = { _, _, _ in }
    /// They were dragged to the trash in the Dock.
    var onDragToTrash: ([String]) -> Void = { _ in }
    /// The rows may change again; see `isHeldStill`.
    var onRelease: () -> Void = {}

    /// For what the table does itself when the menu bar asks for it.
    weak var commands: Commands?

    private(set) var filterText = ""
    private(set) var isHiddenShown = false
    private var held = 0
    private var expected: [Operations.Expected] = []
    /// Entries that are there already and still grow, such as a folder that files are copied into.
    private var growing: [String: Double] = [:]
    /// Files that were cut, by full path: drawn pale until they are pasted.
    private var cut: Set<String> = []
    private var isSelecting = false
    private var isPreparing = false
    private var rowBefore = 0
    private var typed = ""
    private var typedAt = Stopwatch()
    private(set) var rename: RenameField?

    private static let rowIdentifier = NSUserInterfaceItemIdentifier("row")
    private var font = NSFont.systemFont(ofSize: NSFont.systemFontSize)
    private let sizes = ByteCountFormatter()
    private let dates = DateFormatter()

    init(icons: FileIcons) {
        self.icons = icons
        super.init()
        sizes.countStyle = .file
        dates.dateStyle = .medium
        dates.timeStyle = .short
        // "Today, 14:03"
        dates.doesRelativeDateFormatting = true

        for column in Column.allCases {
            let tableColumn = NSTableColumn(identifier: column.identifier)
            tableColumn.title = column.title
            tableColumn.width = column.width
            tableColumn.minWidth = column == .name ? 120 : 50
            tableColumn.headerCell.alignment = column == .size ? .right : .left
            tableColumn.sortDescriptorPrototype = NSSortDescriptor(
                key: column.rawValue, ascending: true)
            tableColumn.isHidden = column == .kind
            tableView.addTableColumn(tableColumn)
        }
        tableView.sortDescriptors = [NSSortDescriptor(key: Column.name.rawValue, ascending: true)]
        tableView.columnAutoresizingStyle = .firstColumnOnlyAutoresizingStyle
        tableView.style = .fullWidth
        // One height for all rows: the table never has to ask 100,000 rows for theirs.
        tableView.rowHeight = 22
        tableView.usesAlternatingRowBackgroundColors = true
        tableView.allowsMultipleSelection = true
        tableView.allowsColumnReordering = false
        tableView.dataSource = self
        tableView.delegate = self
        tableView.target = self
        tableView.doubleAction = #selector(doubleClicked(_:))
        tableView.registerForDraggedTypes(
            [.fileURL] + NSFilePromiseReceiver.readableDraggedTypes.map { .init($0) })
        tableView.setDraggingSourceOperationMask([.copy, .move, .generic, .link], forLocal: true)
        tableView.setDraggingSourceOperationMask(
            [.copy, .move, .generic, .link, .delete], forLocal: false)
        tableView.files = self

        scrollView.documentView = tableView
        scrollView.hasVerticalScroller = true
        scrollView.hasHorizontalScroller = true
        scrollView.autohidesScrollers = true
        scrollView.borderType = .noBorder
        scrollView.drawsBackground = true
    }

    // MARK: What is shown

    var sortColumn: Column {
        tableView.sortDescriptors.first?.key.flatMap(Column.init(rawValue:)) ?? .name
    }
    var isAscending: Bool { tableView.sortDescriptors.first?.ascending ?? true }

    /// Another folder. The entry with the name `cursor` is selected, or the first one.
    func show(_ listing: Listing?, folder: String, cursor: String = "") {
        endRename(accept: false)
        self.listing = listing
        self.folder = folder
        typed = ""
        expected = []
        growing = [:]
        if let listing {
            if isHiddenShown == false { listing.showHidden(false) }
            if !filterText.isEmpty { listing.filter(filterText) }
            // A new listing is in name order already.
            if sortColumn != .name || !isAscending { sortListing() }
        }
        tableView.reloadData()
        let row = cursor.isEmpty ? nil : listing?.find(cursor).flatMap { listing?.row(ofID: $0) }
        select(rows: [row ?? 0])
        tableView.scrollRowToVisible(row ?? 0)
        onChange()
    }

    /// The same folder as it is now. Everything that a person did stays.
    func refresh(_ new: Listing) {
        guard let old = listing else { return }
        let cursor = cursorPath
        rowBefore = max(0, tableView.selectedRow)
        new.takeOver(old)
        listing = new
        rowsChanged(cursor: cursor)
    }

    /// After something was opened, closed or read again inside of the listing.
    func rowsChanged(cursor: String?) {
        // The views of the rows stay and get new contents: making them again costs far more. The table
        // drops the selection of rows that are gone, which says nothing about the marks.
        isSelecting = true
        tableView.noteNumberOfRowsChanged()
        isSelecting = false
        refreshRows()
        var rows = listing?.markedRows ?? []
        if rows.isEmpty, let cursor, let row = row(of: cursor) { rows = [row] }
        // What was selected is gone, so the one that took its place is next.
        if rows.isEmpty, cursor != nil, let count = listing?.count, count > 0 {
            rows = [min(rowBefore, count - 1)]
        }
        select(rows: rows)
        onChange()
    }

    /// The order for the listing that comes next.
    func prepareSort(by column: Column, ascending: Bool) {
        isPreparing = true
        sort(by: column, ascending: ascending)
        isPreparing = false
    }

    func sort(by column: Column, ascending: Bool) {
        // The table tells about it, and then the listing is sorted.
        tableView.sortDescriptors = [
            NSSortDescriptor(key: column.rawValue, ascending: ascending)
        ]
    }

    func filter(_ text: String) {
        guard text != filterText else { return }
        filterText = text
        keepingSelection {
            let stopwatch = Stopwatch()
            listing?.filter(text)
            lastFilterMilliseconds = stopwatch.milliseconds
        }
    }

    func showHidden(_ shown: Bool) {
        guard shown != isHiddenShown else { return }
        isHiddenShown = shown
        keepingSelection { listing?.showHidden(shown) }
    }

    func use(textSize: Double, striped: Bool) {
        tableView.usesAlternatingRowBackgroundColors = striped
        guard font.pointSize != textSize else { return }
        font = .systemFont(ofSize: textSize)
        tableView.rowHeight = (textSize * 1.7).rounded()
        refreshRows()
    }

    private func sortListing() {
        let stopwatch = Stopwatch()
        listing?.sort(by: sortColumn.sortKey, ascending: isAscending)
        lastSortMilliseconds = stopwatch.milliseconds
    }

    private func keepingSelection(_ change: () -> Void) {
        endRename(accept: false)
        let cursor = cursorPath
        rowBefore = 0
        change()
        rowsChanged(cursor: cursor ?? "")
        if tableView.selectedRow >= 0 { tableView.scrollRowToVisible(tableView.selectedRow) }
    }

    /// Fills the rows that have views, which are those on the screen and a few around them.
    func refreshRows() {
        tableView.enumerateAvailableRowViews { view, row in
            if let view = view as? FileRowView { fill(view, row: row) }
        }
    }

    private func fill(_ view: FileRowView, row: Int) {
        guard let listing else { return }
        guard let file = listing[row] else {
            fillExpected(view, index: row - listing.count)
            return
        }
        let path = joined(folder, listing.path(of: file.id))
        icons.want(path)
        var contents = RowContents()
        for column in Column.allCases { contents.texts[column] = text(of: file, in: column) }
        contents.icon = icons.icon(for: file, path: path)
        contents.depth = file.depth
        contents.isOpened = file.isFolderLike ? file.isOpened : nil
        contents.isBroken = file.kind == .brokenLink
        contents.isPale = file.isHidden || cut.contains(path)
        contents.tags = icons.tags(of: path)
        contents.share = file.depth == 0 ? growing[file.name] : nil
        if rename?.path == path { contents.texts[.name] = "" }
        view.show(contents, font: font)
    }

    private func fillExpected(_ view: FileRowView, index: Int) {
        guard expected.indices.contains(index) else { return }
        let file = expected[index]
        var contents = RowContents()
        contents.texts[.name] = file.name
        contents.icon = icons.icon(for: FileRow(expected: file), path: "")
        contents.isPale = true
        contents.share = file.share
        view.show(contents, font: font)
    }

    private func text(of file: FileRow, in column: Column) -> String {
        switch column {
        case .name: file.name
        case .size: file.isFolderLike ? "--" : file.size.map(sizes.string(fromByteCount:)) ?? ""
        case .modified: file.modified.map(dates.string(from:)) ?? ""
        case .kind: icons.kind(of: file)
        }
    }

    /// Files that jobs are going to create here. Those that have a row by now are drawn there.
    func setExpected(_ files: [Operations.Expected]) {
        guard let listing, !(files.isEmpty && expected.isEmpty && growing.isEmpty) else { return }
        var (new, there): ([Operations.Expected], [String: Double]) = ([], [:])
        for file in files {
            if listing.find(file.name) == nil { new.append(file) } else { there[file.name] = file.share }
        }
        let countBefore = expected.count
        (expected, growing) = (new, there)
        if new.count != countBefore {
            isSelecting = true
            tableView.noteNumberOfRowsChanged()
            isSelecting = false
            onChange()
        }
        refreshRows()
    }

    var expectedCount: Int { expected.count }

    func setCut(_ paths: Set<String>) {
        guard paths != cut else { return }
        cut = paths
        refreshRows()
    }

    // MARK: The selection

    /// The last selected entry, as a path inside of the folder.
    var cursorPath: String? { cursorID.flatMap { listing?.path(of: $0) } }
    var cursorID: UInt32? { listing?[tableView.selectedRow]?.id }

    func row(of path: String) -> Int? {
        listing?.find(path).flatMap { listing?.row(ofID: $0) }
    }

    /// True if it is there and can be seen.
    @discardableResult
    func setCursor(_ path: String) -> Bool {
        guard let row = row(of: path) else { return false }
        select(rows: [row])
        tableView.scrollRowToVisible(row)
        onChange()
        return true
    }

    /// The full paths of what an operation is about.
    var chosenPaths: [String] {
        guard let listing else { return [] }
        return listing.chosen.map { joined(folder, listing.path(of: $0)) }
    }

    /// Every other change of the marks goes through here.
    func changeMarks(_ change: (Listing) -> Void) {
        guard let listing else { return }
        change(listing)
        select(rows: listing.markedRows)
        onChange()
    }

    /// Adds to what is selected. A single row is only where the cursor is, and nobody has chosen that file.
    func addMarks(_ add: (Listing) -> Void) {
        changeMarks { listing in
            if listing.marks.count <= 1 { listing.markAll(.none) }
            add(listing)
        }
    }

    private func select(rows: IndexSet) {
        isSelecting = true
        let rows = rows.filteredIndexSet { $0 < (listing?.count ?? 0) }
        tableView.selectRowIndexes(rows, byExtendingSelection: false)
        listing?.mark(only: rows)
        isSelecting = false
    }

    // MARK: Holding still

    /// Nobody may replace the rows while a menu is open, files are dragged or a name is changed.
    var isHeldStill: Bool { held > 0 || rename != nil }

    func holdStill(_ hold: Bool) {
        held += hold ? 1 : -1
        if !isHeldStill { onRelease() }
    }

    // MARK: Changing a name in its row

    /// Doing it again selects the next part of the name.
    func startRename() {
        if let rename {
            rename.selectNextPart()
            return
        }
        let row = tableView.selectedRow
        guard let listing, let file = listing[row] else { return }
        tableView.scrollRowToVisible(row)
        let field = RenameField(name: file.name, path: joined(folder, listing.path(of: file.id)), font: font)
        field.isTaken = { [weak self] name in
            guard let self, name != file.name else { return false }
            let place = parentOf("/" + listing.path(of: file.id))
            guard let there = self.listing?.find(String(joined(place, name).dropFirst())) else {
                return false
            }
            // On most Macs "photo" and "Photo" are the same name, and changing one to the other is fine.
            return there != file.id
        }
        field.onEnd = { [weak self] name, way in self?.finishRename(name, way) }
        var place = tableView.frameOfCell(atColumn: 0, row: row)
        let left = RowPlaces.textLeft(depth: file.depth) - 2
        place.origin.x += left
        place.size.width -= left
        let height = field.intrinsicContentSize.height
        field.frame = NSRect(
            x: place.minX, y: (place.midY - height / 2).rounded(), width: place.width, height: height)
        rename = field
        tableView.addSubview(field)
        refreshRows()
        field.begin()
    }

    func endRename(accept: Bool) {
        rename?.end(accept: accept)
    }

    private func finishRename(_ name: String?, _ way: RenameField.Way) {
        guard let field = rename else { return }
        rename = nil
        field.removeFromSuperview()
        refreshRows()
        if way != .elsewhere { tableView.window?.makeFirstResponder(tableView) }
        if let name { onRename(field.path, name) }
        if way == .next || way == .previous {
            let row = tableView.selectedRow + (way == .next ? 1 : -1)
            if listing?[row] != nil {
                select(rows: [row])
                startRename()
            }
        }
        if !isHeldStill { onRelease() }
    }

    // MARK: Keys and clicks

    /// More letters make the search narrower; the same letter again goes to the next name with it.
    func type(_ text: String) {
        guard let listing else { return }
        if typedAt.milliseconds > 1000 { typed = "" }
        typedAt = Stopwatch()
        let same = !typed.isEmpty && typed.allSatisfy { String($0) == text }
        typed += text
        let row = max(0, tableView.selectedRow)
        var found = listing.findStart(typed, from: typed.count == 1 ? row + 1 : row)
        if found == nil && same { found = listing.findStart(text, from: row + 1) }
        if let found {
            select(rows: [found])
            tableView.scrollRowToVisible(found)
            onChange()
        }
    }

    var isTyping: Bool { !typed.isEmpty && typedAt.milliseconds < 1000 }

    /// Right: opens the folder in its place, or goes into it. Left: closes it, or goes to the folder around.
    func goInside(_ inside: Bool) {
        guard let listing, let file = listing[tableView.selectedRow] else { return }
        if inside {
            guard file.isFolderLike else { return }
            if !file.isOpened {
                onOpenInside(file.id)
            } else if let next = listing[tableView.selectedRow + 1], next.depth > file.depth {
                setCursor(listing.path(of: next.id))
            }
        } else if file.isOpened {
            toggle(file)
        } else if let parent = listing.parent(of: file.id) {
            setCursor(listing.path(of: parent))
        }
    }

    private func toggle(_ file: FileRow) {
        guard let listing else { return }
        if file.isOpened {
            let cursor = cursorPath
            rowBefore = listing.row(ofID: file.id) ?? 0
            listing.closeFolder(file.id)
            rowsChanged(cursor: cursor)
        } else {
            onOpenInside(file.id)
        }
    }

    /// A click on the arrow before a folder opens or closes it. True if this was one.
    fileprivate func arrowClicked(_ point: NSPoint) -> Bool {
        let row = tableView.row(at: point)
        guard let file = listing?[row], file.isFolderLike else { return false }
        let cell = tableView.frameOfCell(atColumn: 0, row: row)
        let left = cell.minX + CGFloat(file.depth) * RowPlaces.indent
        guard (left - 4..<left + RowPlaces.arrow).contains(point.x) else { return false }
        toggle(file)
        return true
    }

    /// Where the icon of the selected row is on the screen, so that Quick Look can grow out of it.
    var cursorIconOnScreen: NSRect? {
        let row = tableView.selectedRow
        guard let file = listing?[row], let window = tableView.window else { return nil }
        let cell = tableView.frameOfCell(atColumn: 0, row: row)
        let place = NSRect(
            x: cell.minX + RowPlaces.iconLeft(depth: file.depth), y: cell.midY - 8, width: 16, height: 16)
        guard tableView.visibleRect.intersects(place) else { return nil }
        return window.convertToScreen(tableView.convert(place, to: nil))
    }

    @objc private func doubleClicked(_ sender: Any?) {
        guard let file = listing?[tableView.clickedRow], NSEvent.modifierFlags.isDisjoint(with: [.shift, .control])
        else { return }
        onOpen(file.id)
    }

    // MARK: Columns

    var hiddenColumns: [String] {
        tableView.tableColumns.filter(\.isHidden).map(\.identifier.rawValue)
    }
    var columnWidths: [String: Double] {
        Dictionary(
            uniqueKeysWithValues: tableView.tableColumns.filter {
                $0.identifier != Column.name.identifier
            }.map { ($0.identifier.rawValue, Double($0.width)) })
    }

    func setColumns(hidden: [String], widths: [String: Double]) {
        for column in tableView.tableColumns where column.identifier != Column.name.identifier {
            column.isHidden = hidden.contains(column.identifier.rawValue)
            if let width = widths[column.identifier.rawValue] {
                column.width = min(max(width, 50), 600)
            }
        }
        fitColumns()
    }

    /// The name takes what the other columns leave.
    func fitColumns() {
        let others = tableView.tableColumns.dropFirst().filter { !$0.isHidden }.reduce(0) {
            $0 + $1.width + tableView.intercellSpacing.width
        }
        let room = scrollView.contentSize.width - others - tableView.intercellSpacing.width
        tableView.tableColumns.first?.width = max(120, room)
    }
}

// MARK: - The table asks and tells

extension FileTable: NSTableViewDataSource, @preconcurrency NSTableViewDelegate {
    func numberOfRows(in tableView: NSTableView) -> Int {
        (listing?.count ?? 0) + expected.count
    }

    func tableView(
        _ tableView: NSTableView, sortDescriptorsDidChange oldDescriptors: [NSSortDescriptor]
    ) {
        guard !isPreparing, tableView.sortDescriptors != oldDescriptors else { return }
        keepingSelection { sortListing() }
        onSort()
    }

    func tableView(_ tableView: NSTableView, rowViewForRow row: Int) -> NSTableRowView? {
        let view =
            tableView.makeView(withIdentifier: Self.rowIdentifier, owner: nil) as? FileRowView
            ?? FileRowView(identifier: Self.rowIdentifier, tableView: tableView)
        fill(view, row: row)
        return view
    }

    /// The row draws its cells itself. Without this method the table would not ask for row views.
    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int)
        -> NSView?
    {
        nil
    }

    func tableView(
        _ tableView: NSTableView, selectionIndexesForProposedSelection proposed: IndexSet
    ) -> IndexSet {
        // What is only on its way cannot be selected.
        let count = listing?.count ?? 0
        return expected.isEmpty ? proposed : proposed.filteredIndexSet { $0 < count }
    }

    func tableViewSelectionDidChange(_ notification: Notification) {
        guard !isSelecting else { return }
        listing?.mark(only: tableView.selectedRowIndexes)
        onChange()
    }

    func tableViewColumnDidResize(_ notification: Notification) {
        tableView.enumerateAvailableRowViews { view, _ in
            (view as? FileRowView)?.columnsChanged()
        }
        if NSEvent.pressedMouseButtons != 0 { onColumns() }
    }

    func tableView(_ tableView: NSTableView, userCanChangeVisibilityOf column: NSTableColumn) -> Bool {
        column.identifier != Column.name.identifier
    }

    func tableView(_ tableView: NSTableView, userDidChangeVisibilityOf columns: [NSTableColumn]) {
        fitColumns()
        refreshRows()
        onColumns()
    }

    // MARK: Dragging out

    func tableView(_ tableView: NSTableView, pasteboardWriterForRow row: Int)
        -> (any NSPasteboardWriting)?
    {
        guard let listing, let file = listing[row] else { return nil }
        return NSURL(
            fileURLWithPath: joined(folder, listing.path(of: file.id)), isDirectory: file.isFolderLike)
    }

    func tableView(
        _ tableView: NSTableView, draggingSession session: NSDraggingSession,
        willBeginAt screenPoint: NSPoint, forRowIndexes rowIndexes: IndexSet
    ) {
        holdStill(true)
        session.draggingFormation = .list
    }

    func tableView(
        _ tableView: NSTableView, draggingSession session: NSDraggingSession,
        endedAt screenPoint: NSPoint, operation: NSDragOperation
    ) {
        let paths = chosenPaths
        holdStill(false)
        if operation == .delete { onDragToTrash(paths) }
    }

    // MARK: Dropping in

    func tableView(
        _ tableView: NSTableView, validateDrop info: any NSDraggingInfo, proposedRow row: Int,
        proposedDropOperation operation: NSTableView.DropOperation
    ) -> NSDragOperation {
        guard listing != nil else { return [] }
        // On a folder, or anywhere else into the folder that is shown.
        let point = tableView.convert(info.draggingLocation, from: nil)
        let over = tableView.row(at: point)
        let isOnFolder = listing?[over]?.isFolderLike == true
        tableView.setDropRow(isOnFolder ? over : -1, dropOperation: .on)
        return Drops.operation(for: info, into: dropFolder(row: isOnFolder ? over : -1))
    }

    func tableView(
        _ tableView: NSTableView, acceptDrop info: any NSDraggingInfo, row: Int,
        dropOperation: NSTableView.DropOperation
    ) -> Bool {
        let target = dropFolder(row: row)
        return Drops.accept(info, into: target) { [weak self] paths, moving in
            self?.onDrop(paths, target, moving)
        }
    }

    private func dropFolder(row: Int) -> String {
        guard let listing, let file = listing[row], file.isFolderLike else { return folder }
        return joined(folder, listing.path(of: file.id))
    }
}

/// What happens to files that are dropped somewhere, by the rules of the Finder.
@MainActor
enum Drops {
    static func paths(_ info: any NSDraggingInfo) -> [String] {
        let urls = info.draggingPasteboard.readObjects(
            forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true])
        return (urls as? [URL] ?? []).map(Paths.of)
    }

    /// On the same disk they move, to another one they are copied. Option always copies, Command always
    /// moves.
    static func operation(for info: any NSDraggingInfo, into folder: String) -> NSDragOperation {
        let allowed = info.draggingSourceOperationMask
        guard let first = paths(info).first else {
            // Files that do not exist yet, such as a picture out of Photos.
            return allowed.contains(.copy) ? .copy : []
        }
        if first == folder || inside(of: first, folder) != nil { return [] }
        let held = NSEvent.modifierFlags
        let wantsMove =
            held.contains(.command) || (!held.contains(.option) && isSameDisk(first, folder))
        if wantsMove, allowed.contains(.move) || allowed.contains(.generic) {
            // Where they are already.
            return parentOf(first) == folder ? [] : .move
        }
        return allowed.contains(.copy) ? .copy : []
    }

    static func accept(
        _ info: any NSDraggingInfo, into folder: String,
        _ done: @escaping @MainActor (_ paths: [String], _ moving: Bool) -> Void
    ) -> Bool {
        let operation = operation(for: info, into: folder)
        guard operation != [] else { return false }
        let paths = paths(info)
        if !paths.isEmpty {
            // The other program waits until this returns.
            DispatchQueue.main.async { done(paths, operation == .move) }
            return true
        }
        let promises =
            info.draggingPasteboard.readObjects(forClasses: [NSFilePromiseReceiver.self])
            as? [NSFilePromiseReceiver] ?? []
        for promise in promises {
            promise.receivePromisedFiles(
                atDestination: URL(fileURLWithPath: folder), options: [:], operationQueue: OperationQueue()
            ) { @Sendable _, _ in }
        }
        return !promises.isEmpty
    }

    private static func isSameDisk(_ one: String, _ other: String) -> Bool {
        var (first, second) = (stat(), stat())
        return lstat(one, &first) == 0 && stat(other, &second) == 0 && first.st_dev == second.st_dev
    }
}

/// The table with the keys and clicks that a file manager adds to it.
@MainActor
final class FileTableView: NSTableView {
    fileprivate weak var files: FileTable?
    private var renameLater: Task<Void, Never>?

    override func becomeFirstResponder() -> Bool {
        let done = super.becomeFirstResponder()
        if done { files?.onFocus() }
        return done
    }

    override func keyDown(with event: NSEvent) {
        renameLater?.cancel()
        guard let files, let key = Key(event) else {
            super.keyDown(with: event)
            return
        }
        // A space belongs to a name while somebody types one.
        if key.name == "space", key.modifiers.isEmpty, files.isTyping {
            files.type(" ")
            return
        }
        if files.onKey(event) { return }
        switch (key.name, key.modifiers) {
        case ("right", []): files.goInside(true)
        case ("left", []): files.goInside(false)
        case ("escape", []): files.changeMarks { $0.markAll(.none) }
        case _ where key.modifiers.isDisjoint(with: [.command, .control]) && key.name.count == 1:
            files.type(event.characters ?? key.name)
        default: super.keyDown(with: event)
        }
    }

    override func mouseDown(with event: NSEvent) {
        renameLater?.cancel()
        guard let files else { return }
        let point = convert(event.locationInWindow, from: nil)
        if files.rename != nil { files.endRename(accept: true) }
        if files.arrowClicked(point) {
            window?.makeFirstResponder(self)
            return
        }
        let row = row(at: point)
        let wasAlone = selectedRowIndexes == [row] && window?.firstResponder === self
        let place = event.locationInWindow
        super.mouseDown(with: event)

        // Like in the Finder: a second, slow click on a name changes it.
        guard wasAlone, event.clickCount == 1, Key.isPlain(event), files.isOnName(point, row: row),
            let up = window?.currentEvent, abs(up.locationInWindow.x - place.x) < 3,
            abs(up.locationInWindow.y - place.y) < 3
        else { return }
        renameLater = Task { [weak self] in
            try? await Task.sleep(for: .seconds(NSEvent.doubleClickInterval))
            guard !Task.isCancelled, let self, selectedRowIndexes == [row],
                window?.firstResponder === self, window?.isKeyWindow == true
            else { return }
            self.files?.startRename()
        }
    }

    // MARK: What text fields can do too. The menu bar asks whoever has the keys.

    private static let edits: [Selector: String] = [
        #selector(undo(_:)): "edit.undo", #selector(redo(_:)): "edit.redo",
        #selector(cut(_:)): "edit.cut", #selector(copy(_:)): "edit.copy",
        #selector(paste(_:)): "edit.paste", #selector(selectAll(_:)): "mark.all",
    ]

    @objc func undo(_ sender: Any?) { files?.commands?.run("edit.undo") }
    @objc func redo(_ sender: Any?) { files?.commands?.run("edit.redo") }
    @objc func cut(_ sender: Any?) { files?.commands?.run("edit.cut") }
    @objc func copy(_ sender: Any?) { files?.commands?.run("edit.copy") }
    @objc func paste(_ sender: Any?) { files?.commands?.run("edit.paste") }
    override func selectAll(_ sender: Any?) { files?.commands?.run("mark.all") }

    override func validateUserInterfaceItem(_ item: any NSValidatedUserInterfaceItem) -> Bool {
        guard let commands = files?.commands, let id = item.action.flatMap({ Self.edits[$0] }),
            let command = commands[id]
        else {
            return super.validateUserInterfaceItem(item)
        }
        (item as? CommandItem)?.update()
        return commands.isPossible(command)
    }

    // MARK: Services of other programs, such as "New Terminal at Folder"

    override func validRequestor(
        forSendType sendType: NSPasteboard.PasteboardType?,
        returnType: NSPasteboard.PasteboardType?
    ) -> Any? {
        if returnType == nil, sendType == .fileURL || sendType == .init("NSFilenamesPboardType"),
            selectedRow >= 0
        {
            return self
        }
        return super.validRequestor(forSendType: sendType, returnType: returnType)
    }

    @objc func writeSelection(
        to board: NSPasteboard, types: [NSPasteboard.PasteboardType]
    ) -> Bool {
        guard let paths = files?.chosenPaths, !paths.isEmpty else { return false }
        board.clearContents()
        return board.writeObjects(paths.map { URL(fileURLWithPath: $0) as NSURL })
    }

    override func menu(for event: NSEvent) -> NSMenu? {
        guard let files else { return nil }
        window?.makeFirstResponder(self)
        let row = row(at: convert(event.locationInWindow, from: nil))
        if row >= 0, !selectedRowIndexes.contains(row) {
            selectRowIndexes([row], byExtendingSelection: false)
        }
        return files.onMenu(row >= 0 && files.listing?[row] != nil)
    }
}

extension FileTable {
    fileprivate func isOnName(_ point: NSPoint, row: Int) -> Bool {
        guard let file = listing?[row] else { return false }
        let cell = tableView.frameOfCell(atColumn: 0, row: row)
        let left = cell.minX + RowPlaces.textLeft(depth: file.depth)
        let width = (file.name as NSString).size(withAttributes: [.font: font]).width
        return (left..<min(cell.maxX, left + width)).contains(point.x)
    }
}

extension Key {
    static func isPlain(_ event: NSEvent) -> Bool {
        event.modifierFlags.isDisjoint(with: [.command, .shift, .control, .option])
    }
}
