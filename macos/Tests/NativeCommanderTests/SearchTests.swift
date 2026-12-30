import AppKit
import XCTest

@testable import NativeCommander

/// Looking for files below a folder, and all files of a folder in one list.
@MainActor
final class SearchTests: WindowTestCase {
    private var pane: Pane { controller.active }
    private var bar: SearchBar { pane.search }

    override func setUp() async throws {
        try await super.setUp()
        try make(folder: "place/src/ui")
        try make(folder: "place/docs")
        try make(folder: "place/.hidden")
        try make("place/readme.md", "# Harbour\nBoats and ships\n")
        try make("place/src/main.rs", "fn main() {\n    let boat = 1;\n    let boats = 2;\n}\n")
        try make("place/src/ui/boat.png", "\0boat")
        try make("place/docs/boat.txt", "at the pier\n")
        try make("place/.hidden/boat", "x")
        pane.open(joined(root, "place"))
        try await opened()
    }

    /// What is in the list, with the way from the folder in which the search began.
    private var paths: [String] {
        guard let listing = list.listing else { return [] }
        return (0..<listing.count).compactMap { listing[$0].map { listing.path(of: $0.id) } }
    }

    private func found(_ wanted: String..., file: StaticString = #filePath, line: UInt = #line) async throws {
        try await until("\(wanted) are found", file: file, line: line) {
            pane.showsFound && !pane.isReading && Set(paths) == Set(wanted)
        }
        XCTAssertEqual(paths.count, wanted.count, file: file, line: line)
    }

    /// What a person types into the field that has the keys.
    private func write(_ text: String, in field: SearchField? = nil) {
        let field = field ?? bar.name
        XCTAssertNotNil(field.currentEditor())
        field.currentEditor()?.selectAll(nil)
        field.currentEditor()?.insertText(text)
    }

    func testFindsWhileTyping() async throws {
        controller.commands.run("go.search")
        XCTAssertTrue(pane.isSearching)
        XCTAssertTrue(bar.hasKeys)
        XCTAssertFalse(pane.showsFound, "nothing was typed yet, so the folder stays")
        write("boat")
        try await found("src/ui/boat.png", "docs/boat.txt")
        XCTAssertTrue(bar.hasKeys)
        write("boat .t")
        try await found("docs/boat.txt")
        XCTAssertEqual(list.contents(ofRow: 0).texts[.name], "boat.txt")
        XCTAssertEqual(list.contents(ofRow: 0).texts[.place], "docs")
        XCTAssertFalse(list.tableView.tableColumns.first { $0.identifier == Column.place.identifier }!.isHidden)
        XCTAssertTrue(pane.view.count.stringValue.hasPrefix("1 found"), pane.view.count.stringValue)
        XCTAssertEqual(pane.view.strip.titles, ["Search: boat .t"])

        // The keys go to the list, and Escape goes back to the folder.
        XCTAssertTrue(
            bar.control(bar.name, textView: NSTextView(), doCommandBy: #selector(NSResponder.moveDown(_:))))
        XCTAssertTrue(window.firstResponder === list.tableView)
        XCTAssertEqual(cursor, "docs/boat.txt")
        press("escape")
        XCTAssertFalse(pane.isSearching)
        XCTAssertFalse(pane.view.isSearchShown)
        try await until("the folder is there again") { names() == ["docs", "src", "readme.md"] }
        XCTAssertEqual(cursor, "docs")
        XCTAssertTrue(list.tableView.tableColumns.first { $0.identifier == Column.place.identifier }!.isHidden)
    }

    func testFlatViewShowsTheFilesOfAllFolders() async throws {
        controller.commands.run("view.flat")
        try await found("src/ui/boat.png", "docs/boat.txt", "src/main.rs", "readme.md")
        XCTAssertTrue(pane.isFlat)
        XCTAssertEqual(pane.view.strip.titles, ["All in place"])
        list.sort(by: .size, ascending: false)
        XCTAssertEqual(paths.first, "src/main.rs")
        controller.commands.run("go.search")
        write("boat")
        try await found("src/ui/boat.png", "docs/boat.txt")
        XCTAssertFalse(pane.isFlat)
        controller.commands.run("view.flat")
        try await found("src/ui/boat.png", "docs/boat.txt", "src/main.rs", "readme.md")
        list.setCursor("docs/boat.txt")
        controller.commands.run("view.flat")
        try await until("the folder is there again") { !pane.showsFound && !pane.isReading }
        XCTAssertEqual(cursor, "docs")
    }

    func testAnEmptyFieldShowsTheFolder() async throws {
        controller.commands.run("go.search")
        write("b")
        try await until("something is found") { pane.showsFound }
        write("")
        try await until("the folder is there again") { names() == ["docs", "src", "readme.md"] }
        XCTAssertTrue(pane.isSearching)
        XCTAssertTrue(bar.hasKeys)
    }

    func testFindsTextWithItsLine() async throws {
        controller.commands.run("go.searchText")
        write("BOAT", in: bar.contents)
        try await found("src/main.rs", "readme.md")
        let row = try XCTUnwrap(paths.firstIndex(of: "src/main.rs"))
        XCTAssertEqual(list.contents(ofRow: row).texts[.line], "2: let boat = 1;  (2 lines)")
        XCTAssertEqual(list.rows, .foundLines)
    }

    func testAWrongExpressionKeepsWhatWasFound() async throws {
        controller.commands.run("go.search")
        write("boat")
        try await found("src/ui/boat.png", "docs/boat.txt")
        var query = bar.query
        (query.isRegex, query.name) = (true, "(boat")
        bar.show(query)
        let before = bar.height(for: 500)
        bar.onChange(false)
        XCTAssertGreaterThan(bar.height(for: 500), before)
        XCTAssertEqual(names().count, 2)
    }

    func testChipsNarrowItDown() async throws {
        controller.commands.run("go.search")
        write("boat")
        var query = bar.query
        (query.extensions, query.withHidden) = ("txt, md", true)
        bar.show(query)
        bar.onChange(false)
        try await found("docs/boat.txt")
        XCTAssertEqual(bar.chips.map(\.title), ["txt, md", "With Hidden Files"])
        bar.chips[0].performClick(nil)
        try await found(".hidden/boat", "src/ui/boat.png", "docs/boat.txt")
        XCTAssertEqual(bar.chips.map(\.title), ["With Hidden Files"])
        // The menu says what is on, and what is chosen there becomes a chip.
        let menu = bar.filterMenu()
        XCTAssertEqual(menu.item(withTitle: "Hidden Files Too")?.state, .on)
        let folders = try XCTUnwrap(menu.item(withTitle: "What")?.submenu?.item(withTitle: "Only Folders"))
        _ = folders.target?.perform(folders.action, with: folders)
        XCTAssertEqual(bar.chips.map(\.title), ["Only Folders", "With Hidden Files"])
        try await until("no folder is found") { pane.view.shownMessage == "Nothing Was Found" }
    }

    func testBackReturnsToTheResults() async throws {
        controller.commands.run("go.search")
        write("ui")
        try await found("src/ui")
        pane.takeKeys()
        press("return")
        try await until("the folder is open") { !pane.showsFound && !pane.isReading }
        XCTAssertFalse(pane.isSearching)
        XCTAssertEqual(names(), ["boat.png"])
        XCTAssertEqual(pane.folder, joined(root, "place/src/ui"))
        controller.commands.run("go.back")
        try await found("src/ui")
        XCTAssertEqual(bar.query.name, "ui")
        XCTAssertEqual(cursor, "src/ui")
        controller.commands.run("go.forward")
        try await until("the folder is open") { !pane.showsFound && !pane.isReading }
        XCTAssertEqual(names(), ["boat.png"])
    }

    func testATabKeepsItsResults() async throws {
        controller.commands.run("go.search")
        write("boat")
        try await found("src/ui/boat.png", "docs/boat.txt")
        pane.takeKeys()
        controller.commands.run("tab.new")
        try await until("the folder is open") { !pane.showsFound && !pane.isReading }
        XCTAssertFalse(pane.isSearching)
        controller.commands.run("tab.next")
        try await found("src/ui/boat.png", "docs/boat.txt")
        XCTAssertTrue(pane.isSearching)
        XCTAssertTrue(pane.view.isSearchShown)
    }

    func testShowsAFileInItsFolder() async throws {
        controller.commands.run("go.search")
        write("boat txt")
        try await found("docs/boat.txt")
        pane.takeKeys()
        controller.commands.run("go.reveal")
        try await until("its folder is open") { !pane.showsFound && !pane.isReading }
        XCTAssertEqual(pane.folder, joined(root, "place/docs"))
        XCTAssertEqual(cursor, "boat.txt")
        XCTAssertFalse(controller.commands.run("go.reveal"))
    }

    func testRenamesAndUndoes() async throws {
        controller.commands.run("go.search")
        write("boat")
        try await found("src/ui/boat.png", "docs/boat.txt")
        pane.takeKeys()
        list.setCursor("docs/boat.txt")
        press("f2")
        XCTAssertEqual(list.rename?.stringValue, "boat.txt")
        list.rename?.stringValue = "canoe.txt"
        list.endRename(accept: true)
        // It stays in the list, although it has another name now.
        try await found("src/ui/boat.png", "docs/canoe.txt")
        XCTAssertTrue(exists("place/docs/canoe.txt"))
        try await until("the cursor is on it") { cursor == "docs/canoe.txt" }
        try await quiet()
        controller.commands.run("edit.undo")
        try await found("src/ui/boat.png", "docs/boat.txt")
    }

    func testMovesFromManyFolders() async throws {
        controller.commands.run("go.search")
        write("boat")
        try await found("src/ui/boat.png", "docs/boat.txt")
        pane.takeKeys()
        press("cmd+a")
        XCTAssertEqual(marked().count, 2)
        controller.commands.run("file.move")
        try await until("both are there") { exists("right/boat.txt") && exists("right/boat.png") }
        try await until("nothing is left") { names().isEmpty }
        try await quiet()
        controller.commands.run("edit.undo")
        try await found("src/ui/boat.png", "docs/boat.txt")
    }

    func testAnotherFolderOfThePath() async throws {
        controller.commands.run("go.search")
        write("boat")
        try await found("src/ui/boat.png", "docs/boat.txt")
        pane.view.path.onOpen(joined(root, "place/src"))
        try await found("ui/boat.png")
        pane.closeSearch()
        try await until("the first folder is open") { !pane.showsFound && !pane.isReading }
        XCTAssertEqual(pane.folder, joined(root, "place"))
    }

    func testWhatWasFilteredIsLookedForBelow() async throws {
        controller.filterText = "boat"
        XCTAssertEqual(names(), [])
        controller.commands.run("go.search")
        XCTAssertEqual(controller.filterText, "")
        try await found("src/ui/boat.png", "docs/boat.txt")
    }

    func testTheNextStartOpensTheFolder() async throws {
        controller.commands.run("go.search")
        write("boat")
        pane.searchIn(joined(root, "place/src"))
        try await found("ui/boat.png")
        XCTAssertEqual(pane.state().tabs.map(\.folder), [joined(root, "place")])
    }

    func testResultsAreAListWhereThereWereColumns() async throws {
        press("cmd+3")
        controller.commands.run("go.search")
        write("boat")
        try await found("src/ui/boat.png", "docs/boat.txt")
        XCTAssertEqual(list.mode, .list)
        pane.closeSearch()
        try await until("the folder is there again") { !pane.showsFound && !pane.isReading }
        XCTAssertEqual(list.mode, .columns)
        XCTAssertEqual(names(), ["docs", "src", "readme.md"])
        press("cmd+1")
        controller.commands.run("view.flat")
        try await until("the files are there") { pane.showsFound && names().count == 4 }
        XCTAssertEqual(list.mode, .icons)
    }
}
