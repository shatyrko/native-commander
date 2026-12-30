import AppKit
import SwiftUI

/// What stands beside the list of a pane in the view with columns: the folders above to its left, and to
/// its right what is under the cursor, a folder or a file. The list itself stays the one of the pane, so
/// everything works in it as ever; the others only show, and a click in one of them takes the pane there.
@MainActor
final class FileColumns {
    private final class Side {
        let table: FileTable
        /// What it shows or will show soon; nothing if it is not used.
        var folder: String?
        var cursor = ""
        var request = 0

        init(_ table: FileTable) { self.table = table }
    }

    private struct Kept {
        let listing: Listing
        let scroll: CGFloat
    }

    let info = FileInfoModel()
    private lazy var infoView: NSView = NSHostingView(rootView: FileInfoPage(model: info))
    private let table: FileTable
    private var above: [Side] = []
    private let below: Side
    private(set) var isOn = false
    private var area = NSRect.zero
    /// What was shown a moment ago, so that nothing flickers while a folder is read again.
    private var kept: [String: Kept] = [:]
    private var follow: Task<Void, Never>?
    private var moved = Stopwatch()

    /// Somebody chose something in another column.
    var onOpen: (_ folder: String, _ cursor: String) -> Void = { _, _ in }
    /// Other folders are shown now.
    var onFolders: () -> Void = {}

    private static let least: CGFloat = 170
    private static let most: CGFloat = 300
    /// A cursor that moves faster than this only has to be followed when it stops.
    static let hurry = 90.0

    init(table: FileTable) {
        self.table = table
        below = Side(FileTable(icons: table.icons))
        connect(below)
    }

    private func makeSide() -> Side {
        let side = Side(FileTable(icons: table.icons))
        connect(side)
        return side
    }

    private func connect(_ side: Side) {
        side.table.use(.columns)
        side.table.view.isHidden = true
        side.table.onPick = { [weak self, weak side] name in
            guard let self, let side, let folder = side.folder else { return }
            // Beside the names of a folder above there is nothing to choose.
            if name != nil || side === below { onOpen(folder, name ?? "") }
        }
        side.table.onDrop = { [weak self] in self?.table.onDrop($0, $1, $2) }
    }

    /// The folders that are shown beside the one of the pane.
    var folders: [String] { isOn ? (above + [below]).compactMap(\.folder) : [] }
    /// The columns to the left, from the outermost, and the one to the right; for tests.
    var tablesAbove: [FileTable] { above.filter { $0.folder != nil }.map(\.table) }
    var tableBelow: FileTable? { below.folder == nil ? nil : below.table }

    func use(_ on: Bool) {
        guard on != isOn else { return }
        isOn = on
        follow?.cancel()
        if on {
            for side in above + [below] where side.table.view.superview == nil {
                table.view.addSubview(side.table.view)
            }
            table.view.addSubview(infoView)
            arrive()
            return
        }
        kept = [:]
        for side in above + [below] {
            side.folder = nil
            side.request += 1
            side.table.view.isHidden = true
        }
        infoView.removeFromSuperview()
        info.say("")
        table.view.lines = []
        table.place(area)
        onFolders()
    }

    /// Puts the list of the pane and all others into this room.
    func place(_ area: NSRect) {
        let isNew = area.width != self.area.width
        self.area = area
        guard isOn else {
            table.place(area)
            return
        }
        arrange()
        if isNew { lookBelow() }
    }

    func updateLooks(textSize: Double, hiddenShown: Bool) {
        for side in above + [below] {
            side.table.use(textSize: textSize, striped: false)
            side.table.showHidden(hiddenShown)
        }
    }

    func refreshRows() {
        for side in above + [below] where side.folder != nil { side.table.refreshRows() }
    }

    // MARK: Which folders

    /// Before the list gets another folder: what it shows now may become the column beside it.
    func leave() {
        guard isOn, let listing = table.listing else { return }
        kept[table.folder] = Kept(listing: listing, scroll: table.scrollPosition)
    }

    /// The list shows another folder.
    func arrive() {
        guard isOn else { return }
        for side in above + [below] {
            guard let folder = side.folder, let listing = side.table.listing, side.table.folder == folder
            else { continue }
            if folder == table.folder {
                // It stood in another column a moment ago: the rows stay where they were.
                table.scrollPosition = side.table.scrollPosition
                table.showCursor()
            } else {
                kept[folder] = Kept(listing: listing, scroll: side.table.scrollPosition)
            }
        }
        arrange()
        lookBelow()
        kept = [:]
    }

    /// Decides how many columns there is room for, and what is in those to the left.
    private func arrange() {
        guard isOn, area.width > 0 else { return }
        let fit = max(1, Int(area.width / Self.least))
        let hasBelow = fit > 1
        var chain: [String] = []
        var folder = table.folder
        while folder != "/", chain.count < fit - 2 {
            folder = parentOf(folder)
            chain.insert(folder, at: 0)
        }
        while above.count < chain.count {
            let side = makeSide()
            side.table.use(textSize: table.font.pointSize, striped: false)
            side.table.showHidden(table.isHiddenShown)
            table.view.addSubview(side.table.view)
            above.append(side)
        }
        // A list that has the right folder already is used for it.
        for (index, folder) in chain.enumerated() {
            if let there = above[index...].firstIndex(where: { $0.folder == folder }) {
                above.swapAt(index, there)
            }
        }
        for (index, side) in above.enumerated() {
            if index < chain.count {
                let next = index + 1 < chain.count ? chain[index + 1] : table.folder
                show(side, chain[index], cursor: nameOf(next))
            } else {
                side.folder = nil
                side.request += 1
            }
            side.table.view.isHidden = index >= chain.count
        }

        // Names need no more than so much. The last column takes the rest, and a little more than the
        // others, because it may show a picture.
        let parts = CGFloat(chain.count) + 1 + (hasBelow ? 1.25 : 0)
        let wide = hasBelow ? min((area.width / parts).rounded(), Self.most) : area.width
        var left = area.minX
        var lines: [CGFloat] = []
        func next(_ width: CGFloat) -> NSRect {
            defer { left += width }
            return NSRect(x: left, y: area.minY, width: width, height: area.height)
        }
        for side in above.prefix(chain.count) {
            side.table.view.frame = next(wide - 1)
            lines.append(next(1).minX)
        }
        table.place(next(hasBelow ? wide - 1 : wide))
        if hasBelow {
            lines.append(next(1).minX)
            let rest = next(area.maxX - left)
            below.table.view.frame = rest
            infoView.frame = rest
        } else {
            below.folder = nil
            below.table.view.isHidden = true
            infoView.isHidden = true
        }
        table.view.lines = lines
        onFolders()
    }

    /// The cursor stands on another entry.
    func cursorMoved() {
        guard isOn else { return }
        let isFast = moved.milliseconds < Self.hurry
        moved = Stopwatch()
        follow?.cancel()
        guard isFast else {
            lookBelow()
            return
        }
        follow = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(Self.hurry))
            if !Task.isCancelled { self?.lookBelow() }
        }
    }

    /// What is under the cursor goes into the last column.
    private func lookBelow() {
        guard isOn, area.width >= 2 * Self.least else { return }
        let file = table.cursorID.flatMap { table.listing?.entry($0) }
        let path = table.cursorPath.map { joined(table.folder, $0) }
        if let file, let path, file.isFolderLike, !NSWorkspace.shared.isFilePackage(atPath: path) {
            if below.table.view.isHidden { below.table.show(nil, folder: path) }
            show(below, path, cursor: "")
            below.table.view.isHidden = false
            infoView.isHidden = true
        } else {
            below.folder = nil
            below.request += 1
            below.table.view.isHidden = true
            if let path { info.show(path) } else { info.say("") }
            infoView.isHidden = false
        }
        onFolders()
    }

    // MARK: Reading

    private func show(_ side: Side, _ folder: String, cursor: String) {
        side.cursor = cursor
        let isSame = side.folder == folder && side.table.folder == folder && side.table.listing != nil
        side.folder = folder
        if isSame {
            if !cursor.isEmpty, side.table.cursorPath != cursor { side.table.setCursor(cursor) }
            return
        }
        side.request += 1
        if let kept = kept[folder] {
            present(side, kept.listing, scroll: kept.scroll)
            return
        }
        let now = side.request
        Task { [weak side] in
            // Better nothing than the files of another folder.
            try? await Task.sleep(for: .milliseconds(200))
            guard let side, now == side.request, side.table.folder != folder else { return }
            side.table.show(nil, folder: folder)
        }
        read(side)
    }

    private func read(_ side: Side) {
        guard let folder = side.folder else { return }
        let now = side.request
        Task { [weak self, weak side] in
            let opened = await Listing.open(path: folder)
            guard let self, let side, now == side.request else { return }
            let isAgain = side.table.folder == folder && side.table.listing != nil
            present(side, try? opened.result.get(), scroll: isAgain ? side.table.scrollPosition : nil)
        }
    }

    private func present(_ side: Side, _ listing: Listing?, scroll: CGFloat?) {
        guard let folder = side.folder else { return }
        side.table.prepareSort(by: table.sortColumn, ascending: table.isAscending)
        side.table.show(listing, folder: folder, cursor: side.cursor)
        if let scroll {
            side.table.scrollPosition = scroll
            if !side.cursor.isEmpty { side.table.showCursor() }
        }
    }

    /// This folder has changed on the disk.
    func readAgain(_ folder: String) {
        for side in above + [below] where side.folder == folder {
            side.request += 1
            read(side)
        }
    }

    func sortChanged() {
        for side in above + [below] {
            side.table.sort(by: table.sortColumn, ascending: table.isAscending)
        }
    }
}
