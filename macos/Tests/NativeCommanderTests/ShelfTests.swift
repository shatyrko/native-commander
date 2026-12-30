import AppKit
import XCTest

@testable import NativeCommander

/// The Drop Zone, with files from two folders.
@MainActor
final class ShelfTests: WindowTestCase {
    private var shelf: Shelf { controller.shelf }
    private var files: ShelfView { controller.shelfPanel.files }
    private var said: String { controller.bar.notice?.text ?? "" }

    private func items(_ section: Int = 0) -> [String] { shelf.sections[section].paths.map(nameOf) }
    private func at(_ names: String...) -> [String] { names.map { joined(left, $0) } }

    private func showShelf() async throws {
        controller.showShelf(true)
        try await until("the panel is there") { controller.isShelfShown && files.table.window != nil }
        window.layoutIfNeeded()
    }

    func testFilesAreTakenAlong() async throws {
        list.setCursor("one.txt")
        press("ctrl+cmd+a")
        XCTAssertEqual(items(), ["one.txt"])
        XCTAssertTrue(said.contains("one.txt"), said)
        XCTAssertFalse(controller.isShelfShown)
        // The same once more changes nothing.
        press("ctrl+cmd+a")
        XCTAssertEqual(shelf.count, 1)
        press("ctrl+cmd+z")
        try await until("the panel is there") { controller.isShelfShown }
        list.setCursor("two.txt")
        press("ctrl+cmd+a")
        XCTAssertEqual(items(), ["one.txt", "two.txt"])

        // F5 brings all of them to the folder of the pane, and they stay in the zone.
        controller.activate(1)
        press("opt+cmd+z")
        XCTAssertTrue(files.hasKeys)
        XCTAssertTrue(controller.panes.allSatisfy(\.view.areKeysElsewhere))
        press("cmd+a")
        XCTAssertEqual(files.chosen.count, 2)
        press("f5")
        try await until("both are copied") { exists("right/one.txt") && exists("right/two.txt") }
        try await quiet()
        XCTAssertEqual(shelf.count, 2)
        XCTAssertTrue(exists("left/one.txt"))
        press("escape")
        XCTAssertFalse(files.hasKeys)
        XCTAssertFalse(controller.panes.contains { $0.view.areKeysElsewhere })
    }

    func testWhatIsMovedLeaves() async throws {
        shelf.put(at("one.txt", "two.txt"))
        try await showShelf()
        controller.activate(1)
        files.takeKeys()
        XCTAssertEqual(files.cursor, joined(left, "one.txt"))
        press("f6")
        try await until("it is moved") { exists("right/one.txt") && !exists("left/one.txt") }
        try await until("it is taken off") { items() == ["two.txt"] }
        XCTAssertTrue(exists("left/two.txt"))
    }

    func testTakingOffLeavesTheFileAlone() async throws {
        shelf.put(at("one.txt", "two.txt", "three.jpg"))
        try await showShelf()
        files.takeKeys()
        press("down", "delete")
        XCTAssertEqual(items(), ["one.txt", "three.jpg"])
        XCTAssertEqual(files.cursor, joined(left, "three.jpg"))
        XCTAssertTrue(exists("left/two.txt"))
        XCTAssertNil(window.attachedSheet)
        controller.bar.notice?.undo?()
        XCTAssertEqual(items(), ["one.txt", "two.txt", "three.jpg"])
        // Several at once. In the list of files this key would throw them away.
        files.select(at("one.txt", "two.txt"))
        press("cmd+delete")
        XCTAssertEqual(items(), ["three.jpg"])
        try await quiet()
        XCTAssertTrue(exists("left/one.txt") && exists("left/two.txt"))
    }

    func testSectionsKeepThingsApart() async throws {
        shelf.put(at("one.txt", "two.txt"))
        shelf.addSection("Report")
        try await showShelf()
        // The next things go to the newest section.
        list.setCursor("three.jpg")
        XCTAssertTrue(controller.commands.run("shelf.add"))
        XCTAssertEqual(items(1), ["three.jpg"])
        XCTAssertEqual(files.lines.filter { $0.index == nil }.count, 2)
        // Option and the arrows carry an item over the border.
        files.takeKeys()
        files.select(at("two.txt"))
        press("opt+down")
        XCTAssertEqual(items(0), ["one.txt"])
        XCTAssertEqual(items(1), ["two.txt", "three.jpg"])
        XCTAssertEqual(files.cursor, joined(left, "two.txt"))
        press("opt+down")
        XCTAssertEqual(items(1), ["three.jpg", "two.txt"])
        press("opt+down")
        XCTAssertEqual(items(1), ["three.jpg", "two.txt"])
        press("opt+up", "opt+up")
        XCTAssertEqual(items(0), ["one.txt", "two.txt"])
        // A click on the title folds a section away.
        files.click(row: 0)
        XCTAssertTrue(shelf.sections[0].isFolded)
        XCTAssertEqual(files.visible.map(nameOf), ["three.jpg"])
        press("cmd+a")
        XCTAssertEqual(files.chosen.map(nameOf), ["three.jpg"])
        // The whole section goes, its files stay, and it can be brought back.
        shelf.remove(section: 0)
        XCTAssertEqual(shelf.count, 1)
        XCTAssertTrue(exists("left/one.txt"))
        shelf.takeBack()
        XCTAssertEqual(shelf.count, 3)
        for _ in 0..<10 { shelf.addSection("more") }
        XCTAssertEqual(shelf.sections.count, Shelf.mostSections)
    }

    func testFilesAreDroppedInAndOut() async throws {
        try await showShelf()
        func drop(_ paths: [String], at y: CGFloat, fromShelf: Bool = false) async throws -> NSDragOperation {
            let drag = FakeDrag(paths, over: files.table, at: NSPoint(x: 40, y: y), fromShelf: fromShelf)
            let operation = files.tableView(
                files.table, validateDrop: drag, proposedRow: 0, proposedDropOperation: .above)
            XCTAssertTrue(files.tableView(files.table, acceptDrop: drag, row: 0, dropOperation: .above))
            try await until("they are there") { files.chosen == paths }
            window.layoutIfNeeded()
            return operation
        }
        let first = try await drop(at("one.txt", "two.txt"), at: 150)
        // A program that hears of a move might delete the files.
        XCTAssertFalse(first.contains(.move))
        XCTAssertEqual(items(), ["one.txt", "two.txt"])
        // Between two others, and then to another place.
        let row = try XCTUnwrap(files.row(of: joined(left, "two.txt")))
        _ = try await drop(at("three.jpg"), at: files.table.rect(ofRow: row).minY + 3)
        XCTAssertEqual(items(), ["one.txt", "three.jpg", "two.txt"])
        let own = try await drop(at("one.txt"), at: files.table.rect(ofRow: 2).maxY - 2, fromShelf: true)
        XCTAssertEqual(own, .move)
        XCTAssertEqual(items(), ["three.jpg", "two.txt", "one.txt"])
        XCTAssertTrue(exists("left/one.txt") && exists("left/two.txt") && exists("left/three.jpg"))

        // Out of it they are copied, although both folders are on the same disk.
        let target = controller.panes[1].table
        let out = FakeDrag(at("one.txt"), over: target.tableView, at: NSPoint(x: 60, y: 300), fromShelf: true)
        XCTAssertEqual(Drops.operation(for: out, into: right), .copy)
        XCTAssertTrue(target.accept(out, row: -1))
        try await until("it is copied") { exists("right/one.txt") }
        try await quiet()
        XCTAssertTrue(exists("left/one.txt"))
        XCTAssertEqual(shelf.count, 3)
    }

    func testAnotherProgramGetsTheFile() throws {
        let board = NSPasteboard.withUniqueName()
        defer { board.releaseGlobally() }
        try make("left/50% of é.txt")
        board.writeObjects([ShelfView.dragged(joined(left, "50% of é.txt"))])
        let urls = board.readObjects(forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true])
        XCTAssertEqual((urls as? [URL])?.map(Paths.of), [joined(left, "50% of é.txt")])
    }

    func testNamesAndDisappearances() async throws {
        shelf.put(at("one.txt", "two.txt"))
        // A name that is changed here is changed there, too.
        controller.rename(joined(left, "one.txt"), to: "new.txt", in: controller.active)
        try await until("it has the new name") { items() == ["new.txt", "two.txt"] }
        // What somebody else deletes stays, and is said to be missing.
        try FileManager.default.removeItem(atPath: joined(left, "two.txt"))
        shelf.look()
        try await until("one is missing") { shelf.missing == at("two.txt") }
        XCTAssertEqual(shelf.count, 2)
        XCTAssertTrue(controller.shelfMenu().items.contains { $0.title == "Take off What Was Not Found" })
    }

    func testItIsKeptAndHasALimit() async throws {
        XCTAssertEqual(shelf.put((0..<Shelf.mostItems + 20).map { joined(left, "\($0)") }), Shelf.mostItems)
        controller.putOnShelf(at("one.txt"))
        XCTAssertTrue(said.contains("full"), said)
        shelf.clear()
        XCTAssertEqual(shelf.put(at("one.txt", "one.txt")), 1)
        shelf.addSection("Later")
        shelf.put(at("two.txt"), at: Shelf.Spot(section: 1))
        try await showShelf()
        close()
        try start(folders: false)
        try await opened()
        XCTAssertTrue(controller.isShelfShown)
        XCTAssertEqual(items(0), ["one.txt"])
        XCTAssertEqual(items(1), ["two.txt"])
        XCTAssertEqual(shelf.name(of: 0), "Section 1")
        XCTAssertEqual(shelf.name(of: 1), "Later")
        try await until("somebody has looked") { shelf.fact(joined(left, "one.txt")).exists }
    }

    func testTheButtonShowsWhatIsThere() async throws {
        let button = try XCTUnwrap(controller.shelfButton)
        let peek = controller.shelfPeek
        // Nothing is there, so nothing opens.
        button.onHover(true)
        try await Task.sleep(for: .milliseconds(400))
        XCTAssertFalse(peek.isOpen)
        // Files that are dropped on the button are in the zone.
        let drag = FakeDrag(at("one.txt"), over: button, at: NSPoint(x: 5, y: 5))
        XCTAssertNotEqual(button.draggingEntered(drag), [])
        XCTAssertTrue(peek.isOpen)
        XCTAssertTrue(button.performDragOperation(drag))
        try await until("it is there") { items() == ["one.txt"] }
        XCTAssertEqual(button.title, "1")
        XCTAssertEqual(peek.files.visible.map(nameOf), ["one.txt"])
        button.onHover(false)
        try await until("it closes") { !peek.isOpen }
        button.onHover(true)
        try await until("it opens again") { peek.isOpen }
        // A click shows the panel instead.
        button.performClick(nil)
        XCTAssertFalse(peek.isOpen)
        try await until("the panel is there") { controller.isShelfShown }
        button.onHover(true)
        try await Task.sleep(for: .milliseconds(400))
        XCTAssertFalse(peek.isOpen)
    }

    func testQuickLookGoesThroughTheZone() async throws {
        shelf.put(at("one.txt", "three.jpg"))
        try await showShelf()
        list.setCursor("two.txt")
        files.takeKeys()
        controller.previewedShelf = files
        XCTAssertEqual(controller.previewed.map(nameOf), ["one.txt"])
        press("down")
        XCTAssertEqual(controller.previewed.map(nameOf), ["three.jpg"])
        // Back in the pane it shows the file that is under the cursor there.
        press("escape")
        list.setCursor("one.txt")
        XCTAssertNil(controller.previewedShelf)
        XCTAssertEqual(controller.previewed.map(nameOf), ["one.txt"])
    }

    func testWhileFilesAreDraggedThereIsAWayIn() async throws {
        let edge = controller.shelfEdge
        XCTAssertTrue(edge.isHidden)
        let table = list.tableView
        func hover(_ drag: FakeDrag) { _ = Drops.operation(for: drag, into: right) }
        let drag = FakeDrag(at("one.txt"), over: table, at: NSPoint(x: 60, y: 60))
        hover(drag)
        XCTAssertTrue(edge.isWanted && !edge.isHidden)
        // Nobody tells when a drag has gone, but then it is quiet.
        try await until("it goes away") { edge.isHidden }

        // It takes the files, which stay in their folder.
        hover(drag)
        XCTAssertFalse(edge.draggingEntered(drag).contains(.move))
        try await until("it grows") { edge.frame.width > 100 }
        XCTAssertTrue(controller.panesView.area.contains(edge.frame))
        XCTAssertTrue(edge.performDragOperation(drag))
        try await until("it is there") { items() == ["one.txt"] }
        XCTAssertTrue(said.contains("one.txt"), said)
        XCTAssertTrue(exists("left/one.txt"))
        try await until("it goes away") { edge.isHidden }

        // Not for what comes from the zone, when the zone is there, or when nobody wants it.
        hover(FakeDrag(at("one.txt"), over: table, at: .zero, fromShelf: true))
        XCTAssertFalse(edge.isWanted)
        try await showShelf()
        hover(FakeDrag(at("one.txt"), over: table, at: .zero))
        XCTAssertFalse(edge.isWanted)
        controller.showShelf(false)
        try await until("the panel is hidden") { !controller.isShelfShown }
        store.settings.shelfAtEdge = false
        hover(FakeDrag(at("one.txt"), over: table, at: .zero))
        XCTAssertFalse(edge.isWanted)
    }

    func testAFolderOpensInThePane() async throws {
        shelf.put(at("beta"))
        try await showShelf()
        files.takeKeys()
        press("return")
        try await until("it is open") { controller.active.folder == joined(left, "beta") }
        XCTAssertFalse(files.hasKeys)
    }

    func testTheMenuKnowsWhereFilesCanGo() async throws {
        shelf.put(at("one.txt"))
        controller.active.newTab(joined(left, "Alpha"))
        try await opened()
        let menu = controller.whereToMenu(moving: false)
        XCTAssertEqual(menu.items.map(\.title).dropFirst(), ["Alpha", "right", "left"])
        let entry = try XCTUnwrap(menu.items.first { $0.title == "right" })
        _ = entry.target?.perform(entry.action, with: entry)
        try await until("it is copied") { exists("right/one.txt") }
        XCTAssertEqual(shelf.count, 1)
    }
}
