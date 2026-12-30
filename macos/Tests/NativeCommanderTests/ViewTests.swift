import AppKit
import XCTest

@testable import NativeCommander

/// Icons, columns, the preview and the inspector.
@MainActor
final class ViewTests: WindowTestCase {
    private var grid: FileGrid { list.grid! }
    private var columns: FileColumns { controller.active.columns }

    private func rows(of table: FileTable?) -> [String] { table.map { names($0) } ?? [] }

    // MARK: Icons

    func testTheGridHasTheSameFilesAndSelection() async throws {
        list.setCursor("beta")
        press("cmd+1")
        XCTAssertEqual(list.mode, .icons)
        XCTAssertTrue(window.firstResponder === grid.view)
        XCTAssertTrue(list.scrollView.isHidden)
        XCTAssertEqual(grid.view.numberOfItems(inSection: 0), 5)
        XCTAssertEqual(cursor, "beta")
        XCTAssertEqual(grid.view.selectionIndexPaths, [IndexPath(item: 1, section: 0)])
        window.layoutIfNeeded()
        XCTAssertGreaterThan(grid.view.visibleItems().count, 0)
        press("cmd+2")
        XCTAssertTrue(window.firstResponder === list.tableView)
        XCTAssertEqual(cursor, "beta")
    }

    func testArrowsGoThroughTheGrid() async throws {
        for number in 0..<60 { try make("right/file \(100 + number)") }
        press("tab", "cmd+1")
        try await until("all files are there") { names().count == 60 }
        window.layoutIfNeeded()
        let across = grid.layout.across
        XCTAssertGreaterThan(across, 1)
        press("home")
        press("right", "down")
        XCTAssertEqual(list.cursorRow, across + 1)
        press("shift+right", "shift+down")
        XCTAssertEqual(list.cursorRow, 2 * across + 2)
        XCTAssertEqual(marked().count, across + 2)
        press("shift+up", "shift+up")
        // Back over the place where it began.
        XCTAssertEqual(marked(), ["file \(100 + 2)"] + (3...across + 1).map { "file \(100 + $0)" })
        press("end")
        XCTAssertEqual(marked(), ["file 159"])
        XCTAssertTrue(grid.view.visibleRect.contains(grid.layout.place(of: 59).insetBy(dx: 4, dy: 4)))
        press("down")
        XCTAssertEqual(list.cursorRow, 59)
        type("file 13")
        XCTAssertEqual(cursor, "file 130")
        press("cmd+a")
        XCTAssertEqual(grid.view.selectionIndexPaths.count, 60)
        press("escape")
        XCTAssertEqual(marked(), [])
    }

    func testTheGridOpensAndRenames() async throws {
        press("cmd+1")
        list.setCursor("Alpha")
        press("return")
        try await opened()
        XCTAssertEqual(controller.active.folder, joined(left, "Alpha"))
        XCTAssertEqual(names(), ["inside", "deep.txt"])
        press("delete")
        try await opened()
        XCTAssertEqual(cursor, "Alpha")
        list.setCursor("one.txt")
        press("f2")
        XCTAssertNotNil(list.rename)
        list.rename?.stringValue = "first.txt"
        list.endRename(accept: true)
        try await until("the file has its new name") { cursor == "first.txt" }
        XCTAssertTrue(exists("left/first.txt"))
        XCTAssertTrue(window.firstResponder === grid.view)
    }

    func testPicturesGrow() {
        press("cmd+1")
        let before = (list.tile, grid.layout.across)
        press("cmd+=", "cmd+=")
        XCTAssertGreaterThan(list.tile, before.0)
        XCTAssertEqual(grid.side, list.tile)
        XCTAssertLessThanOrEqual(grid.layout.across, before.1)
        XCTAssertEqual(store.settings.textSize, 13)
        press("cmd+0")
        XCTAssertEqual(list.tile, 96)
    }

    func testAPictureIsMade() async throws {
        let image = NSImage(size: NSSize(width: 200, height: 100), flipped: false) { place in
            NSColor.red.setFill()
            place.fill()
            return true
        }
        let data = try XCTUnwrap(image.tiffRepresentation.flatMap(NSBitmapImageRep.init(data:)))
        try XCTUnwrap(data.representation(using: .png, properties: [:])).write(
            to: URL(fileURLWithPath: joined(right, "red.png")))
        press("tab", "cmd+1")
        try await until("the file is there") { names() == ["red.png"] }
        try await until("its picture is made", seconds: 60) {
            list.picture(ofRow: 0, side: 96, scale: 1)?.isContents == true
        }
        let size = try XCTUnwrap(list.picture(ofRow: 0, side: 96, scale: 1)).image.size
        XCTAssertEqual(size.width / size.height, 2, accuracy: 0.1)
    }

    func testLongNamesGetTwoLines() {
        let font = NSFont.systemFont(ofSize: 13)
        XCTAssertEqual(GridCell.lines(of: "short", width: 100, font: font), ["short"])
        let long = "a very long name that needs more room.txt"
        let lines = GridCell.lines(of: long, width: 100, font: font)
        XCTAssertEqual(lines.count, 2)
        XCTAssertEqual(lines.joined(separator: " "), long)
    }

    // MARK: Columns

    func testColumnsShowTheFoldersAround() async throws {
        controller.showOnePane(true)
        press("cmd+3")
        XCTAssertEqual(list.mode, .columns)
        XCTAssertNil(list.tableView.headerView)
        try await until("the columns are read") {
            columns.tablesAbove.last.map { rows(of: $0) } == ["left", "right", "settings"]
                || columns.tablesAbove.last.map { rows(of: $0) } == ["left", "right"]
        }
        XCTAssertEqual(columns.tablesAbove.last?.cursorPath, "left")
        list.setCursor("Alpha")
        try await until("what is in the folder") { rows(of: columns.tableBelow) == ["inside", "deep.txt"] }
        XCTAssertEqual(columns.tableBelow.map { marked($0) }, [])

        press("right")
        try await opened()
        XCTAssertEqual(controller.active.folder, joined(left, "Alpha"))
        XCTAssertEqual(cursor, "inside")
        XCTAssertEqual(columns.tablesAbove.last?.folder, left)
        XCTAssertEqual(columns.tablesAbove.last?.cursorPath, "Alpha")
        list.setCursor("deep.txt")
        try await until("the file is told about") {
            if case .file(let file) = columns.info.shown { file.path == joined(left, "Alpha/deep.txt") } else { false }
        }
        XCTAssertNil(columns.tableBelow)

        press("left")
        try await opened()
        XCTAssertEqual(controller.active.folder, left)
        XCTAssertEqual(cursor, "Alpha")
        // A click in another column goes there.
        columns.tablesAbove.last?.onPick?("right")
        try await opened()
        XCTAssertEqual(controller.active.folder, root)
        XCTAssertEqual(cursor, "right")
        // Something new in a column that is not the one of the pane.
        try make("right/new.txt")
        try await until("the column is read again") { rows(of: columns.tableBelow) == ["new.txt"] }

        press("cmd+2")
        XCTAssertTrue(columns.folders.isEmpty)
        XCTAssertNotNil(list.tableView.headerView)
    }

    func testTheViewBelongsToTheTab() async throws {
        press("cmd+1", "cmd+t", "cmd+3")
        try await opened()
        press("ctrl+tab")
        try await opened()
        XCTAssertEqual(list.mode, .icons)
        press("cmd+=")
        let tile = list.tile
        close()
        try start(folders: false)
        try await opened()
        XCTAssertEqual(list.mode, .icons)
        XCTAssertEqual(list.tile, tile, accuracy: 1)
        press("ctrl+tab")
        XCTAssertEqual(list.mode, .columns)
    }

    // MARK: Beside the list

    func testThePreviewTakesTheOtherPane() async throws {
        list.setCursor("one.txt")
        press("opt+cmd+p")
        XCTAssertTrue(controller.panes[1].view.isHidden)
        XCTAssertNotNil(controller.previewView.superview)
        try await until("the file is shown") {
            if case .file(let file) = controller.preview.shown { file.path == joined(left, "one.txt") } else { false }
        }
        press("tab")
        XCTAssertFalse(controller.panes[1].view.isHidden)
        XCTAssertTrue(controller.panes[0].view.isHidden)
        press("opt+cmd+p")
        XCTAssertFalse(controller.panes[0].view.isHidden)
        XCTAssertNil(controller.previewView.superview)
    }

    func testTheInspectorTellsAboutTheFile() async throws {
        controller.inspectorItem.isCollapsed = false
        let inspector = controller.inspector
        list.setCursor("two.txt")
        func file() -> FileFacts? { if case .file(let file) = inspector.shown { file } else { nil } }
        try await until("the file is told about") { file()?.path == joined(left, "two.txt") }
        let facts = inspector.facts(of: try XCTUnwrap(file()))
        XCTAssertEqual(facts.first { $0.name == "Bytes" }?.value, Texts.count(2000))
        XCTAssertTrue(facts.first { $0.name == "Access" }?.value.hasPrefix("rw-") == true)
        list.setCursor("Alpha")
        try await until("the folder is counted") {
            file().map { inspector.facts(of: $0).first { $0.name == "Inside" }?.value } == "1 file, 1 folder"
        }
        press("cmd+a")
        XCTAssertEqual(marked().count, 5)
        try await until("the selection is told about") {
            if case .words = inspector.shown { true } else { false }
        }
        XCTAssertEqual(
            inspector.shown, .words("5 items selected", [Texts.size(2310)], symbol: "square.on.square"))
    }

    func testPermissionsAreWrittenLikeLsDoes() {
        XCTAssertEqual(FileFacts.letters(0o644), "rw-r--r--")
        XCTAssertEqual(FileFacts.letters(0o4755), "rwsr-xr-x")
        XCTAssertEqual(FileFacts.letters(0o1666), "rw-rw-rwT")
    }
}
