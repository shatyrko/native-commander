import AppKit
import CNativeCommander

enum Column: String, CaseIterable, Codable {
    /// The place and the line are only there for what a search has found.
    case name, place, line, size, modified, kind

    static let usual = [name, size, modified, kind]

    var title: String {
        switch self {
        case .name: "Name"
        case .place: "Folder"
        case .line: "Line"
        case .size: "Size"
        case .modified: "Date Modified"
        case .kind: "Kind"
        }
    }

    /// Nothing for what a list cannot be sorted by.
    var sortKey: NcSortKey? {
        switch self {
        case .name: NC_SORT_NAME
        case .place, .line: nil
        case .size: NC_SORT_SIZE
        case .modified: NC_SORT_MODIFIED
        case .kind: NC_SORT_KIND
        }
    }

    var width: CGFloat {
        switch self {
        case .name: 280
        case .place: 200
        case .line: 320
        case .size: 76
        case .modified: 150
        case .kind: 120
        }
    }

    var identifier: NSUserInterfaceItemIdentifier { .init(rawValue) }
}

/// How the files of a folder are shown.
enum ViewMode: String, Codable, CaseIterable {
    case list, icons, columns
}

/// Shows a listing in a table. It holds no rows: each one is fetched from the core when the table
/// asks for its view, and the table asks only for the rows on the screen.
///
/// The selection of the table and the marks of the core are the same thing here. A selection is kept as row
/// numbers by the table, so after every change of the rows it is made again from the marks.
@MainActor
final class FileTable: NSObject {
    /// Holds the table, or the grid in its place, and perhaps other columns beside it.
    let view = ListHolder()
    let tableView = FileTableView()
    let scrollView = NSScrollView()
    private(set) var grid: FileGrid?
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
    /// Left, in the view with columns: to the folder above.
    var onLeave: () -> Void = {}
    /// A click, if this is only a column beside the list of the pane: the name, or nothing for the ground.
    var onPick: ((String?) -> Void)?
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
    /// The pictures of the grid have another size.
    var onTile: () -> Void = {}
    /// The rows may change again; see `isHeldStill`.
    var onRelease: () -> Void = {}

    /// For what the table does itself when the menu bar asks for it.
    weak var commands: Commands?

    private(set) var filterText = ""
    private(set) var isHiddenShown = false
    private(set) var mode = ViewMode.list
    /// Whether the rows are those of a folder or what a search has found.
    enum Rows { case folder, found, foundLines }
    private(set) var rows = Rows.folder
    private(set) var tile: CGFloat = 96
    private var isStriped = true
    var arePicturesShown = true { didSet { if arePicturesShown != oldValue { refreshRows() } } }
    /// The README of a small folder, below its files.
    let readme = PaleReadme()
    /// What a person has hidden in the list. The view with columns shows only names.
    private var hidden: Set<String> = [Column.kind.rawValue]
    /// The one of macOS, and the one for a theme.
    private var header: NSTableHeaderView?
    private lazy var themedHeader = ThemedHeader(frame: header?.frame ?? .zero)
    /// The row that was selected last, where the table cannot know it.
    private var lead: Int?
    private var held = 0
    private var expected: [Operations.Expected] = []
    /// Entries that are there already and still grow, such as a folder that files are copied into.
    private var growing: [String: Double] = [:]
    /// Folders whose sizes are being counted, by their paths from the folder.
    private var counted: Set<String> = []
    /// Files that were cut, by full path: drawn pale until they are pasted.
    private var cut: Set<String> = []
    private var isSelecting = false
    private var isPreparing = false
    private var rowBefore = 0
    private var typed = ""
    private var typedAt = Stopwatch()
    private(set) var rename: RenameField?

    private static let rowIdentifier = NSUserInterfaceItemIdentifier("row")
    private(set) var font = NSFont.systemFont(ofSize: NSFont.systemFontSize)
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
            if column.sortKey != nil {
                tableColumn.sortDescriptorPrototype = NSSortDescriptor(
                    key: column.rawValue, ascending: true)
            }
            tableColumn.isHidden = isHidden(tableColumn)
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
        tableView.registerForDraggedTypes(Self.draggedTypes)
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
        header = tableView.headerView
        view.addSubview(scrollView)
        view.addSubview(readme)
        view.onPlace = { [weak self] in self?.place($0) }
    }

    static let draggedTypes: [NSPasteboard.PasteboardType] =
        Drops.types + NSFilePromiseReceiver.readableDraggedTypes.map { .init($0) }

    // MARK: List, icons, columns

    /// Whoever has the keys while a person works in this list.
    var keyView: NSView { mode == .icons ? grid?.view ?? tableView : tableView }
    /// The part that scrolls.
    var shownScrollView: NSScrollView { mode == .icons ? grid?.scrollView ?? scrollView : scrollView }

    func place(_ area: NSRect) {
        scrollView.frame = area
        grid?.place(area)
        if mode == .columns { fitColumns() }
        placeReadme()
    }

    func use(_ mode: ViewMode) {
        guard mode != self.mode else { return }
        endRename(accept: false)
        let hadKeys = tableView.window?.firstResponder === keyView
        let row = cursorRow
        self.mode = mode
        if mode == .icons, grid == nil {
            let grid = FileGrid(files: self)
            grid.font = font
            grid.side = tile
            self.grid = grid
            view.addSubview(grid.scrollView)
            grid.place(scrollView.frame)
        }
        // First the new one gets the keys, or AppKit would give them to somebody else.
        shownScrollView.isHidden = false
        if hadKeys { tableView.window?.makeFirstResponder(keyView) }
        scrollView.isHidden = mode == .icons
        grid?.scrollView.isHidden = mode != .icons

        showHeader()
        scrollView.tile()
        for column in tableView.tableColumns { column.isHidden = isHidden(column) }
        use(textSize: font.pointSize, striped: isStriped)
        fitColumns()
        closeFolders()
        grid?.reload()
        refreshRows()
        scroll(to: row)
        placeReadme()
    }

    /// Only the list can show a folder inside of another one.
    private func closeFolders() {
        guard mode != .list, let listing, !listing.openedFolders.isEmpty else { return }
        let cursor = cursorPath
        for id in listing.openedFolders { listing.closeFolder(id) }
        rowsChanged(cursor: cursor)
    }

    /// Before the listing of another kind comes.
    func use(_ rows: Rows) {
        guard rows != self.rows else { return }
        self.rows = rows
        for column in tableView.tableColumns { column.isHidden = isHidden(column) }
        fitColumns()
    }

    func setTile(_ side: CGFloat) {
        let side = min(max(side.rounded(), Self.tiles.lowerBound), Self.tiles.upperBound)
        guard side != tile else { return }
        tile = side
        grid?.side = side
        scroll(to: cursorRow)
        onTile()
    }

    static let tiles: ClosedRange<CGFloat> = 48...320

    private func scroll(to row: Int) {
        guard row >= 0 else { return }
        if mode == .icons { grid?.scroll(to: row) } else { tableView.scrollRowToVisible(row) }
    }

    func showCursor() { scroll(to: cursorRow) }

    /// How far it is scrolled.
    var scrollPosition: CGFloat {
        get { shownScrollView.contentView.bounds.minY }
        set {
            if mode == .icons { grid?.view.layoutSubtreeIfNeeded() }
            let clip = shownScrollView.contentView
            clip.scroll(to: NSPoint(x: clip.bounds.minX, y: newValue))
            shownScrollView.reflectScrolledClipView(clip)
        }
    }

    /// Only the list has room below its files, and only if all of them are on the screen.
    func placeReadme() {
        guard mode == .list, rows == .folder, listing != nil, readme.hasText else {
            readme.isHidden = true
            return
        }
        let last = shownCount == 0 ? NSRect.zero : tableView.rect(ofRow: shownCount - 1)
        let top = view.convert(NSPoint(x: 0, y: last.maxY), from: tableView).y + 18
        readme.place(
            in: NSRect(x: 16, y: top, width: view.bounds.width - 32, height: view.bounds.height - top - 4))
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
        counted = []
        if let listing {
            // What a search has found a person wants to see.
            if !isHiddenShown, rows == .folder { listing.showHidden(false) }
            if !filterText.isEmpty { listing.filter(filterText) }
            // A new listing is in name order already.
            if sortColumn != .name || !isAscending { sortListing() }
        }
        tableView.reloadData()
        grid?.reload()
        let row = cursor.isEmpty ? nil : listing?.find(cursor).flatMap { listing?.row(ofID: $0) }
        // Beside the list of the pane nothing is chosen until somebody goes there.
        select(rows: onPick != nil && row == nil ? [] : [row ?? 0])
        scroll(to: row ?? 0)
        readme.show(nil)
        onChange()
    }

    /// The same folder as it is now. Everything that a person did stays.
    func refresh(_ new: Listing) {
        guard let old = listing else { return }
        let cursor = cursorPath
        rowBefore = max(0, cursorRow)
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
        grid?.reload()
        refreshRows()
        var rows = listing?.markedRows ?? []
        if rows.isEmpty, let cursor, let row = row(of: cursor) { rows = [row] }
        // What was selected is gone, so the one that took its place is next.
        if rows.isEmpty, cursor != nil, let count = listing?.count, count > 0 {
            rows = [min(rowBefore, count - 1)]
        }
        select(rows: rows)
        placeReadme()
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
        if rows == .folder { keepingSelection { listing?.showHidden(shown) } }
    }

    func use(textSize: Double, striped: Bool) {
        isStriped = striped
        looksChanged()
        guard font.pointSize != textSize else { return }
        font = .systemFont(ofSize: textSize)
        tableView.rowHeight = (textSize * 1.7).rounded()
        grid?.font = font
        refreshRows()
    }

    /// The colors, the stripes, or what belongs to them.
    func looksChanged() {
        let look = Look.now
        let isThemed = look.theme != nil
        let isStriped = isStriped && mode != .columns
        tableView.usesAlternatingRowBackgroundColors = isStriped && !isThemed
        tableView.stripes = isStriped ? look.stripe : nil
        if isThemed || tableView.isThemed {
            tableView.backgroundColor = look.ground
            scrollView.backgroundColor = look.ground
        }
        tableView.isThemed = isThemed
        showHeader()
        grid?.looksChanged()
    }

    private func showHeader() {
        let wanted = mode == .columns ? nil : Look.now.theme == nil ? header : themedHeader
        guard tableView.headerView !== wanted else { return }
        tableView.headerView = wanted
        scrollView.tile()
    }

    /// The sizes of these folders are being counted; the listing has what is known by now.
    func sizesChanged(counted folders: Set<String>) {
        counted = folders
        // Nobody could follow rows that change their places while the numbers grow.
        if folders.isEmpty, sortColumn == .size, !isHeldStill {
            keepingPlace { sortListing() }
        } else {
            refreshRows()
        }
    }

    private func keepingPlace(_ change: () -> Void) {
        let (cursor, scroll) = (cursorPath, scrollPosition)
        change()
        rowsChanged(cursor: cursor)
        scrollPosition = scroll
    }

    private func sortListing() {
        let stopwatch = Stopwatch()
        if let key = sortColumn.sortKey { listing?.sort(by: key, ascending: isAscending) }
        lastSortMilliseconds = stopwatch.milliseconds
    }

    private func keepingSelection(_ change: () -> Void) {
        endRename(accept: false)
        let cursor = cursorPath
        rowBefore = 0
        change()
        rowsChanged(cursor: cursor ?? "")
        scroll(to: cursorRow)
    }

    /// Fills the rows that have views, which are those on the screen and a few around them.
    func refreshRows() {
        if mode == .icons {
            grid?.refresh()
            return
        }
        tableView.enumerateAvailableRowViews { view, row in
            (view as? FileRowView)?.show(contents(ofRow: row), font: font)
        }
    }

    /// Files, and those that are on their way.
    var shownCount: Int { (listing?.count ?? 0) + expected.count }

    func contents(ofRow row: Int) -> RowContents {
        guard let listing else { return RowContents() }
        guard let file = listing[row] else { return expectedContents(index: row - listing.count) }
        let path = joined(folder, listing.path(of: file.id))
        if !listing.isPacked(file.id) { icons.want(path) }
        var contents = RowContents()
        for column in Column.usual { contents.texts[column] = text(of: file, in: column) }
        if !counted.isEmpty, file.isFolderLike, counted.contains(listing.path(of: file.id)) {
            contents.texts[.size] = file.size.map { sizes.string(fromByteCount: $0) + "…" } ?? "…"
        }
        if rows != .folder, let found = listing.found(file.id) {
            contents.texts[.place] = found.place
            if let line = found.line {
                let more = found.lineCount > 1 ? "  (\(Texts.count(found.lineCount)) lines)" : ""
                contents.texts[.line] = "\(found.lineNumber): \(line)\(more)"
            }
        }
        contents.icon = icons.icon(for: file, path: path)
        if arePicturesShown, icons.hasPicture(file), !listing.isPacked(file.id) {
            let wish = Thumbnails.Wish(
                path: path, stamp: stamp(of: file), side: Thumbnails.side(for: RowPlaces.icon),
                scale: tableView.window?.backingScaleFactor ?? 2, isPacked: false)
            if let picture = icons.thumbnails.find(wish), picture.isContents {
                contents.picture = picture.image
            }
        }
        contents.depth = file.depth
        contents.isOpened = file.isFolderLike ? file.isOpened : nil
        contents.isBroken = file.kind == .brokenLink
        contents.isPale = file.isHidden || cut.contains(path)
        contents.tags = icons.tags(of: path)
        contents.share = file.depth == 0 && rows == .folder ? growing[file.name] : nil
        contents.isColumn = mode == .columns
        if rename?.path == path { contents.texts[.name] = "" }
        return contents
    }

    /// For the grid: what is in the file, or until that is known the icon of its kind.
    func picture(ofRow row: Int, side: CGFloat, scale: CGFloat) -> Thumbnails.Picture? {
        guard let listing else { return nil }
        guard let file = listing[row] else {
            let index = row - listing.count
            guard expected.indices.contains(index) else { return nil }
            return icons.largeIcon(for: FileRow(expected: expected[index])).map {
                .init(image: $0, isContents: false)
            }
        }
        let isPacked = listing.isPacked(file.id)
        // Of an archive that has to be unpacked from its beginning, only the icons are shown.
        let isPossible = !isPacked || (!file.isFolderLike && listing.isQuick(file.id))
        let wish = Thumbnails.Wish(
            path: joined(folder, listing.path(of: file.id)),
            stamp: stamp(of: file),
            side: Thumbnails.side(for: side), scale: scale, isPacked: isPacked)
        return (isPossible ? icons.thumbnails.find(wish) : nil)
            ?? icons.largeIcon(for: file).map { .init(image: $0, isContents: false) }
    }

    /// Says whether a picture is still right. The size of a folder is only what somebody has counted.
    private func stamp(of file: FileRow) -> String {
        "\(file.isFolderLike ? -1 : file.size ?? -1) \(file.modified?.timeIntervalSince1970 ?? 0)"
    }

    private func expectedContents(index: Int) -> RowContents {
        var contents = RowContents()
        guard expected.indices.contains(index) else { return contents }
        let file = expected[index]
        contents.texts[.name] = file.name
        contents.icon = icons.icon(for: FileRow(expected: file), path: "")
        contents.isPale = true
        contents.share = file.share
        contents.isColumn = mode == .columns
        return contents
    }

    private func text(of file: FileRow, in column: Column) -> String {
        switch column {
        case .name: name(of: file)
        case .place, .line: ""
        case .size: file.size.map(sizes.string(fromByteCount:)) ?? (file.isFolderLike ? "--" : "")
        case .modified: file.modified.map(dates.string(from:)) ?? ""
        case .kind: mode == .columns ? "" : icons.kind(of: file)
        }
    }

    /// What was found is listed with its path, and the folder has a column of its own.
    func name(of file: FileRow) -> String { rows == .folder ? file.name : nameOf(file.name) }

    /// Files that jobs are going to create here. Those that have a row by now are drawn there.
    func setExpected(_ files: [Operations.Expected]) {
        guard let listing, !(files.isEmpty && expected.isEmpty && growing.isEmpty) else { return }
        // Among what was found, nobody looks for what comes into this one folder.
        let files = rows == .folder ? files : []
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
            grid?.reload()
            placeReadme()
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
    var cursorID: UInt32? { listing?[cursorRow]?.id }
    /// The row that was selected last, or -1.
    var cursorRow: Int {
        if let lead, tableView.selectedRowIndexes.contains(lead) { return lead }
        return tableView.selectedRow
    }

    func row(of path: String) -> Int? {
        listing?.find(path).flatMap { listing?.row(ofID: $0) }
    }

    /// True if it is there and can be seen.
    @discardableResult
    func setCursor(_ path: String) -> Bool {
        guard let row = row(of: path) else { return false }
        select(rows: [row])
        scroll(to: row)
        onChange()
        return true
    }

    /// The full paths of what an operation is about.
    var chosenPaths: [String] {
        guard let listing else { return [] }
        return listing.chosen.map { joined(folder, listing.path(of: $0)) }
    }

    /// Whether something of it lies in an archive, where nothing can be changed.
    var isChoicePacked: Bool {
        guard let listing else { return false }
        return !listing.archive.isEmpty || listing.marks.packed > 0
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

    private func select(rows: IndexSet, tellGrid: Bool = true) {
        isSelecting = true
        lead = nil
        let rows = rows.filteredIndexSet { $0 < (listing?.count ?? 0) }
        tableView.selectRowIndexes(rows, byExtendingSelection: false)
        listing?.mark(only: rows)
        isSelecting = false
        if tellGrid { grid?.follow() }
    }

    /// What a person has selected in the grid.
    func choose(rows: IndexSet, cursor: Int?, tellGrid: Bool = true) {
        select(rows: rows, tellGrid: tellGrid)
        lead = cursor
        onChange()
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
        let row = cursorRow
        guard let listing, let file = listing[row], !listing.isPacked(file.id) else { return }
        scroll(to: row)
        let now = name(of: file)
        let field = RenameField(name: now, path: joined(folder, listing.path(of: file.id)), font: font)
        field.isTaken = { [weak self] name in
            guard let self, name != now else { return false }
            let place = parentOf("/" + listing.path(of: file.id))
            guard let there = self.listing?.find(String(joined(place, name).dropFirst())) else {
                return false
            }
            // On most Macs "photo" and "Photo" are the same name, and changing one to the other is fine.
            return there != file.id
        }
        field.onEnd = { [weak self] name, way in self?.finishRename(name, way) }
        let height = field.intrinsicContentSize.height
        if mode == .icons, let grid {
            let place = grid.namePlace(ofRow: row)
            field.alignment = .center
            field.frame = NSRect(x: place.minX, y: place.minY - 2, width: place.width, height: height)
        } else {
            var place = tableView.frameOfCell(atColumn: 0, row: row)
            let left = RowPlaces.textLeft(depth: file.depth, isColumn: mode == .columns) - 2
            place.origin.x += left
            place.size.width -= left
            field.frame = NSRect(
                x: place.minX, y: (place.midY - height / 2).rounded(), width: place.width, height: height)
        }
        rename = field
        keyView.addSubview(field)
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
        if way != .elsewhere { keyView.window?.makeFirstResponder(keyView) }
        if let name { onRename(field.path, name) }
        if way == .next || way == .previous {
            let row = cursorRow + (way == .next ? 1 : -1)
            if listing?[row] != nil {
                select(rows: [row])
                startRename()
            }
        }
        if !isHeldStill { onRelease() }
    }

    // MARK: Keys and clicks

    /// A key that means the same in the list and in the grid. True if this was one.
    func typed(_ event: NSEvent, _ key: Key) -> Bool {
        // A space belongs to a name while somebody types one.
        if key.name == "space", key.modifiers.isEmpty, isTyping {
            type(" ")
            return true
        }
        if onKey(event) { return true }
        if key.name == "escape", key.modifiers.isEmpty {
            changeMarks { $0.markAll(.none) }
        } else if key.modifiers.isDisjoint(with: [.command, .control]), key.name.count == 1 {
            type(event.characters ?? key.name)
        } else {
            return false
        }
        return true
    }

    /// Like in the Finder: a second, slow click on a name changes it.
    func renameLater(row: Int, in view: NSView) -> Task<Void, Never> {
        Task { [weak self, weak view] in
            try? await Task.sleep(for: .seconds(NSEvent.doubleClickInterval))
            guard !Task.isCancelled, let self, let window = view?.window,
                tableView.selectedRowIndexes == [row], window.firstResponder === view, window.isKeyWindow
            else { return }
            startRename()
        }
    }

    /// More letters make the search narrower; the same letter again goes to the next name with it.
    func type(_ text: String) {
        guard let listing else { return }
        if typedAt.milliseconds > 1000 { typed = "" }
        typedAt = Stopwatch()
        let same = !typed.isEmpty && typed.allSatisfy { String($0) == text }
        typed += text
        let row = max(0, cursorRow)
        var found = listing.findStart(typed, from: typed.count == 1 ? row + 1 : row)
        if found == nil && same { found = listing.findStart(text, from: row + 1) }
        if let found {
            select(rows: [found])
            scroll(to: found)
            onChange()
        }
    }

    var isTyping: Bool { !typed.isEmpty && typedAt.milliseconds < 1000 }

    /// Right: opens the folder in its place, or goes into it. Left: closes it, or goes to the folder around.
    func goInside(_ inside: Bool) {
        if mode == .columns, !inside {
            onLeave()
            return
        }
        guard let listing, let file = listing[cursorRow] else { return }
        if mode == .columns {
            if file.isFolderLike { onOpenInside(file.id) }
        } else if inside {
            guard file.isFolderLike else { return }
            if !file.isOpened {
                onOpenInside(file.id)
            } else if let next = listing[cursorRow + 1], next.depth > file.depth {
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
        guard mode == .list, let file = listing?[row], file.isFolderLike else { return false }
        let cell = tableView.frameOfCell(atColumn: 0, row: row)
        let left = cell.minX + CGFloat(file.depth) * RowPlaces.indent
        guard (left - 4..<left + RowPlaces.arrow).contains(point.x) else { return false }
        toggle(file)
        return true
    }

    /// Where the icon of the selected row is on the screen, so that Quick Look can grow out of it.
    var cursorIconOnScreen: NSRect? {
        let row = cursorRow
        guard let file = listing?[row], let window = view.window else { return nil }
        let place: NSRect
        if mode == .icons, let grid {
            place = grid.picturePlace(ofRow: row)
        } else {
            let cell = tableView.frameOfCell(atColumn: 0, row: row)
            let left = RowPlaces.iconLeft(depth: file.depth, isColumn: mode == .columns)
            place = NSRect(x: cell.minX + left, y: cell.midY - 8, width: 16, height: 16)
        }
        guard keyView.visibleRect.intersects(place) else { return nil }
        return window.convertToScreen(keyView.convert(place, to: nil))
    }

    @objc private func doubleClicked(_ sender: Any?) {
        guard let file = listing?[tableView.clickedRow], NSEvent.modifierFlags.isDisjoint(with: [.shift, .control])
        else { return }
        onOpen(file.id)
    }

    // MARK: Columns

    var hiddenColumns: [String] { hidden.sorted() }

    private func isHidden(_ column: NSTableColumn) -> Bool {
        switch Column(rawValue: column.identifier.rawValue) {
        case .name: false
        case .place: rows == .folder || mode == .columns
        case .line: rows != .foundLines || mode == .columns
        default: mode == .columns || hidden.contains(column.identifier.rawValue)
        }
    }

    var columnWidths: [String: Double] {
        Dictionary(
            uniqueKeysWithValues: tableView.tableColumns.filter {
                $0.identifier != Column.name.identifier
            }.map { ($0.identifier.rawValue, Double($0.width)) })
    }

    func setColumns(hidden: [String], widths: [String: Double]) {
        self.hidden = Set(hidden)
        for column in tableView.tableColumns where column.identifier != Column.name.identifier {
            column.isHidden = isHidden(column)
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
        tableView.tableColumns.first?.width = max(mode == .columns ? 40 : 120, room)
    }
}

// MARK: - The table asks and tells

extension FileTable: NSTableViewDataSource, @preconcurrency NSTableViewDelegate {
    func numberOfRows(in tableView: NSTableView) -> Int {
        shownCount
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
        view.show(contents(ofRow: row), font: font)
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
        lead = nil
        listing?.mark(only: tableView.selectedRowIndexes)
        grid?.follow()
        onChange()
    }

    func tableViewColumnDidResize(_ notification: Notification) {
        tableView.enumerateAvailableRowViews { view, _ in
            (view as? FileRowView)?.columnsChanged()
        }
        if NSEvent.pressedMouseButtons != 0 { onColumns() }
    }

    func tableView(_ tableView: NSTableView, userCanChangeVisibilityOf column: NSTableColumn) -> Bool {
        ![Column.name, .place, .line].map(\.identifier).contains(column.identifier)
    }

    func tableView(_ tableView: NSTableView, userDidChangeVisibilityOf columns: [NSTableColumn]) {
        let usual = Set(Column.usual.map(\.identifier))
        hidden = Set(
            tableView.tableColumns.filter { $0.isHidden && usual.contains($0.identifier) }
                .map(\.identifier.rawValue))
        fitColumns()
        refreshRows()
        onColumns()
    }

    // MARK: Dragging out

    func tableView(_ tableView: NSTableView, pasteboardWriterForRow row: Int)
        -> (any NSPasteboardWriting)?
    {
        dragged(row: row)
    }

    func dragged(row: Int) -> (any NSPasteboardWriting)? {
        guard let listing, let file = listing[row] else { return nil }
        let path = joined(folder, listing.path(of: file.id))
        if listing.isPacked(file.id) { return PackedPromise(path: path, isFolder: file.isFolderLike) }
        return NSURL(fileURLWithPath: path, isDirectory: file.isFolderLike)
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
        dragEnded(operation)
    }

    func dragEnded(_ operation: NSDragOperation) {
        let (paths, isPacked) = (chosenPaths, isChoicePacked)
        holdStill(false)
        if operation == .delete, !isPacked { onDragToTrash(paths) }
    }

    // MARK: Dropping in

    func tableView(
        _ tableView: NSTableView, validateDrop info: any NSDraggingInfo, proposedRow row: Int,
        proposedDropOperation operation: NSTableView.DropOperation
    ) -> NSDragOperation {
        guard canTake else { return [] }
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
        accept(info, row: row)
    }

    /// Nothing can be put into an archive.
    var canTake: Bool { listing?.archive.isEmpty == true }

    func accept(_ info: any NSDraggingInfo, row: Int) -> Bool {
        guard canTake else { return false }
        let target = dropFolder(row: row)
        return Drops.accept(info, into: target) { [weak self] paths, moving in
            self?.onDrop(paths, target, moving)
        }
    }

    func dropFolder(row: Int) -> String {
        guard let listing, let file = listing[row], file.isFolderLike else { return folder }
        return joined(folder, listing.path(of: file.id))
    }
}

/// What happens to files that are dropped somewhere, by the rules of the Finder.
@MainActor
enum Drops {
    static let types: [NSPasteboard.PasteboardType] = [.fileURL, FilesOutside.type]

    /// Beside the paths, for what comes out of the Drop Zone.
    static let shelfType = NSPasteboard.PasteboardType("network.native-commander.shelf")
    /// Hears where files are dragged as long as they are, and nothing when they were dropped.
    static var onHover: ((any NSDraggingInfo)?) -> Void = { _ in }

    static func paths(_ info: any NSDraggingInfo) -> [String] {
        FilesOutside.paths(on: info.draggingPasteboard)
    }

    static func isFromShelf(_ info: any NSDraggingInfo) -> Bool {
        info.draggingPasteboard.availableType(from: [shelfType]) != nil
    }

    // MARK: Only remembering where they are

    /// What is in an archive has no place of its own, and nobody could find it again.
    static func canBeKept(_ info: any NSDraggingInfo) -> Bool {
        !FilesOutside.arePacked(on: info.draggingPasteboard) && !paths(info).isEmpty
    }

    /// The files stay where they are. So this is never a move, after which the program that they come from
    /// might delete them.
    static func operationForKeeping(_ info: any NSDraggingInfo) -> NSDragOperation {
        let allowed = info.draggingSourceOperationMask
        return [.link, .copy, .generic].first(where: allowed.contains) ?? []
    }

    // MARK: Copying and moving

    /// On the same disk they move, to another one they are copied. Option always copies, Command always
    /// moves. What comes out of the Drop Zone is from anywhere, so it is copied if nobody holds Command.
    static func operation(for info: any NSDraggingInfo, into folder: String) -> NSDragOperation {
        onHover(info)
        let allowed = info.draggingSourceOperationMask
        if Archives.isFull(folder) { return [] }
        guard let first = paths(info).first else {
            // Files that do not exist yet, such as a picture out of Photos.
            return allowed.contains(.copy) ? .copy : []
        }
        if first == folder || inside(of: first, folder) != nil { return [] }
        let held = NSEvent.modifierFlags
        // Out of an archive nothing can be moved.
        let wantsMove =
            !FilesOutside.arePacked(on: info.draggingPasteboard)
            && (held.contains(.command)
                || (!held.contains(.option) && !isFromShelf(info) && isSameDisk(first, folder)))
        if wantsMove, let move = [NSDragOperation.move, .generic].first(where: allowed.contains) {
            // Where they are already.
            return parentOf(first) == folder ? [] : move
        }
        return allowed.contains(.copy) ? .copy : []
    }

    static func accept(
        _ info: any NSDraggingInfo, into folder: String,
        _ done: @escaping @MainActor (_ paths: [String], _ moving: Bool) -> Void
    ) -> Bool {
        let operation = operation(for: info, into: folder)
        onHover(nil)
        guard operation != [] else { return false }
        let paths = paths(info)
        if !paths.isEmpty {
            // The other program waits until this returns.
            DispatchQueue.main.async { done(paths, operation != .copy) }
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
    /// The stripes of a theme, also below the last row.
    fileprivate(set) var stripes: NSColor? { didSet { if stripes != oldValue { needsDisplay = true } } }
    fileprivate var isThemed = false
    private var renameLater: Task<Void, Never>?

    override var acceptsFirstResponder: Bool { files?.onPick == nil }

    override func drawBackground(inClipRect clipRect: NSRect) {
        super.drawBackground(inClipRect: clipRect)
        let height = rowHeight + intercellSpacing.height
        guard let stripes, height > 0 else { return }
        stripes.setFill()
        var row = max(0, Int(clipRect.minY / height) - 1) | 1
        while CGFloat(row) * height < clipRect.maxY {
            NSRect(x: clipRect.minX, y: CGFloat(row) * height, width: clipRect.width, height: height).fill()
            row += 2
        }
    }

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
        if files.typed(event, key) { return }
        switch (key.name, key.modifiers) {
        case ("right", []): files.goInside(true)
        case ("left", []): files.goInside(false)
        default: super.keyDown(with: event)
        }
    }

    /// The name of the entry there, or nothing beside the names.
    private func name(at point: NSPoint) -> String? {
        files?.listing?[row(at: point)]?.name
    }

    override func mouseDown(with event: NSEvent) {
        renameLater?.cancel()
        guard let files else { return }
        let point = convert(event.locationInWindow, from: nil)
        if let onPick = files.onPick {
            onPick(name(at: point))
            return
        }
        if files.rename != nil { files.endRename(accept: true) }
        if files.arrowClicked(point) {
            window?.makeFirstResponder(self)
            return
        }
        let row = row(at: point)
        let wasAlone = selectedRowIndexes == [row] && window?.firstResponder === self
        let place = event.locationInWindow
        super.mouseDown(with: event)

        guard wasAlone, event.clickCount == 1, Key.isPlain(event), files.isOnName(point, row: row),
            let up = window?.currentEvent, abs(up.locationInWindow.x - place.x) < 3,
            abs(up.locationInWindow.y - place.y) < 3
        else { return }
        renameLater = files.renameLater(row: row, in: self)
    }

    // MARK: What text fields can do too. The menu bar asks whoever has the keys.

    private static let edits: [Selector: String] = [
        #selector(undo(_:)): "edit.undo", #selector(redo(_:)): "edit.redo",
        #selector(cut(_:)): "edit.cut", #selector(copy(_:)): "edit.copy",
        #selector(paste(_:)): "edit.paste", #selector(selectAll(_:)): "mark.all",
    ]

    static func isEdit(_ action: Selector) -> Bool { edits[action] != nil }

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
        let point = convert(event.locationInWindow, from: nil)
        if let onPick = files.onPick {
            onPick(name(at: point))
            return nil
        }
        window?.makeFirstResponder(self)
        let row = row(at: point)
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
        let left = cell.minX + RowPlaces.textLeft(depth: file.depth, isColumn: mode == .columns)
        let width = (file.name as NSString).size(withAttributes: [.font: font]).width
        return (left..<min(cell.maxX, left + width)).contains(point.x)
    }
}

/// Lets others decide where the lists in it are, and draws the lines between them.
@MainActor
final class ListHolder: NSView {
    var onPlace: (NSRect) -> Void = { _ in }
    /// The left edges of the lines, for the view with columns.
    var lines: [CGFloat] = [] { didSet { if lines != oldValue { needsDisplay = true } } }

    override var isFlipped: Bool { true }

    override func resizeSubviews(withOldSize oldSize: NSSize) { onPlace(bounds) }

    override func draw(_ dirtyRect: NSRect) {
        Look.now.ground.setFill()
        dirtyRect.fill()
        Look.now.line.setFill()
        for left in lines { NSRect(x: left, y: 0, width: 1, height: bounds.height).fill() }
    }
}

extension Key {
    static func isPlain(_ event: NSEvent) -> Bool {
        event.modifierFlags.isDisjoint(with: [.command, .shift, .control, .option])
    }
}
