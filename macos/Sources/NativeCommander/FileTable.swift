import AppKit
import CNativeCommander

enum Column: String, CaseIterable {
    case name, size, modified, kind

    var title: String {
        switch self {
        case .name: "Name"
        case .size: "Size"
        case .modified: "Modified"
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
        case .name: 520
        case .size: 90
        case .modified: 180
        case .kind: 100
        }
    }

    var identifier: NSUserInterfaceItemIdentifier { .init(rawValue) }
}

/// Shows a listing in a table. It holds no rows: each one is fetched from the core when the table
/// asks for its view, and the table asks only for the rows on the screen.
@MainActor
final class FileTable: NSObject, NSTableViewDataSource, NSTableViewDelegate {
    let tableView = NSTableView()
    let scrollView = NSScrollView()

    private(set) var listing: Listing?
    private(set) var lastSortMilliseconds: Double?
    private(set) var lastFilterMilliseconds: Double?
    let icons = FileIcons()
    /// Called after the rows have changed.
    var onChange: () -> Void = {}
    /// Called after new icons have arrived.
    var onIconsChange: () -> Void = {}

    private static let rowIdentifier = NSUserInterfaceItemIdentifier("row")

    private let sizes = ByteCountFormatter()
    private let dates = DateFormatter()

    override init() {
        super.init()
        sizes.countStyle = .file
        dates.dateStyle = .medium
        dates.timeStyle = .short

        for column in Column.allCases {
            let tableColumn = NSTableColumn(identifier: column.identifier)
            tableColumn.title = column.title
            tableColumn.width = column.width
            tableColumn.minWidth = 60
            tableColumn.headerCell.alignment = column == .size ? .right : .left
            tableColumn.sortDescriptorPrototype = NSSortDescriptor(
                key: column.rawValue, ascending: true)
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

        scrollView.documentView = tableView
        scrollView.hasVerticalScroller = true
        scrollView.hasHorizontalScroller = true
        scrollView.autohidesScrollers = true
        icons.onArrival = { [weak self] in
            self?.refreshRows()
            self?.onIconsChange()
        }
    }

    func show(_ listing: Listing?, filter: String) {
        self.listing = listing
        if !filter.isEmpty {
            listing?.filter(filter)
        }
        // A new listing is in name order already.
        if let order = tableView.sortDescriptors.first,
            order.key != Column.name.rawValue || !order.ascending
        {
            sortListing(by: order)
        }
        tableView.reloadData()
        select(rows: IndexSet(integer: 0))
        onChange()
    }

    func sort(by column: Column, ascending: Bool) {
        keepingSelection {
            sortListing(by: NSSortDescriptor(key: column.rawValue, ascending: ascending))
        }
    }

    func filter(_ text: String) {
        keepingSelection {
            let stopwatch = Stopwatch()
            listing?.filter(text)
            lastFilterMilliseconds = stopwatch.milliseconds
        }
    }

    private func sortListing(by order: NSSortDescriptor) {
        guard let column = order.key.flatMap(Column.init(rawValue:)) else { return }
        let stopwatch = Stopwatch()
        listing?.sort(by: column.sortKey, ascending: order.ascending)
        lastSortMilliseconds = stopwatch.milliseconds
    }

    /// The table remembers row numbers, but a person has selected files.
    private func keepingSelection(_ change: () -> Void) {
        let selected = tableView.selectedRowIndexes.compactMap { listing?[$0]?.id }
        change()
        // The views of the rows stay and get new contents: making them again costs far more.
        tableView.noteNumberOfRowsChanged()
        refreshRows()
        let rows = IndexSet(selected.compactMap { listing?.row(ofID: $0) })
        select(rows: rows.isEmpty ? IndexSet(integer: 0) : rows)
        onChange()
    }

    /// Fills the rows that have views, which are those on the screen and a few around them.
    private func refreshRows() {
        tableView.enumerateAvailableRowViews { view, row in
            if let view = view as? FileRowView { fill(view, row: row) }
        }
    }

    private func fill(_ view: FileRowView, row: Int) {
        guard let file = listing?[row] else { return }
        view.show(
            Column.allCases.map { text(of: file, in: $0) }, icon: icons.icon(for: file),
            dimmed: file.isHidden)
    }

    private func select(rows: IndexSet) {
        guard let first = rows.first, first < numberOfRows(in: tableView) else { return }
        tableView.selectRowIndexes(rows, byExtendingSelection: false)
        tableView.scrollRowToVisible(first)
    }

    // MARK: NSTableViewDataSource

    func numberOfRows(in tableView: NSTableView) -> Int {
        listing?.count ?? 0
    }

    func tableView(
        _ tableView: NSTableView, sortDescriptorsDidChange oldDescriptors: [NSSortDescriptor]
    ) {
        guard let order = tableView.sortDescriptors.first else { return }
        keepingSelection { sortListing(by: order) }
    }

    // MARK: NSTableViewDelegate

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

    func tableViewColumnDidResize(_ notification: Notification) {
        tableView.enumerateAvailableRowViews { view, _ in
            (view as? FileRowView)?.columnsChanged()
        }
    }

    func tableView(
        _ tableView: NSTableView, typeSelectStringFor tableColumn: NSTableColumn?, row: Int
    ) -> String? {
        tableColumn?.identifier == Column.name.identifier ? listing?[row]?.name : nil
    }

    private func text(of file: FileRow, in column: Column) -> String {
        switch column {
        case .name: file.name
        case .size: file.size.map(sizes.string(fromByteCount:)) ?? ""
        case .modified: file.modified.map(dates.string(from:)) ?? ""
        case .kind:
            switch file.kind {
            case .folder: "Folder"
            case .file: file.fileExtension?.uppercased() ?? "File"
            case .link: "Link"
            case .brokenLink: "Broken link"
            case .other: "Other"
            }
        }
    }
}
