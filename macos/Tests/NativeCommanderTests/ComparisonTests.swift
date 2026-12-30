import AppKit
import XCTest

@testable import NativeCommander

/// Comparing the folders of two panes, and making them alike.
@MainActor
final class ComparisonTests: WindowTestCase {
    private func fill(_ path: String, _ text: String, minutesAgo: Double) throws {
        try make(path, text)
        // Whole seconds are the same on every disk.
        let date = Date(timeIntervalSince1970: 1_700_000_000 - minutesAgo * 60)
        try FileManager.default.setAttributes([.modificationDate: date], ofItemAtPath: joined(root, path))
    }

    /// Three differences and something that is the same: `from` has a newer file and a new folder, `to` has a
    /// file of its own.
    private func prepare() async throws {
        try fill("from/same.txt", "same", minutesAgo: 500)
        try fill("to/same.txt", "same", minutesAgo: 500)
        try fill("from/letter.txt", "the new letter", minutesAgo: 10)
        try fill("to/letter.txt", "old", minutesAgo: 900)
        try fill("from/trip/day/one.txt", "one", minutesAgo: 300)
        try fill("to/only.txt", "only here", minutesAgo: 300)
        controller.panes[0].open(joined(root, "from"))
        controller.panes[1].open(joined(root, "to"))
        try await opened()
    }

    private func compare() async throws -> ComparisonModel {
        XCTAssertTrue(controller.commands.run("file.compare"))
        let model = try XCTUnwrap(controller.sheetModel as? ComparisonModel)
        try await finished(model)
        return model
    }

    private func finished(_ model: ComparisonModel) async throws {
        try await until("everything is compared") { !model.comparison.state.isRunning }
    }

    /// The table in the sheet with its keys.
    private func table() async throws -> ComparisonTableView {
        try await until("the list has the keys") {
            guard let list = window.attachedSheet?.firstResponder as? ComparisonTableView else { return false }
            return list.numberOfRows > 0
        }
        return try XCTUnwrap(window.attachedSheet?.firstResponder as? ComparisonTableView)
    }

    /// "letter.txt >" with < > for the directions, x( and x) for what will be deleted.
    private func lines(_ model: ComparisonModel) -> [String] {
        let signs = ["", " >", " <", " x(", " x)"]
        return model.comparison.lines(from: 0, count: 1000).map { $0.below + signs[Int($0.wish.rawValue)] }
    }

    func testWhatIsNewGoesToTheOtherPane() async throws {
        try await prepare()
        let model = try await compare()
        XCTAssertEqual(lines(model), ["letter.txt >", "only.txt", "trip >"])
        XCTAssertEqual(model.button, "Copy 2 Files")
        let line = model.comparison.lines(from: 1, count: 1)[0]
        XCTAssertFalse(line.left.isThere || line.left.isFolder || line.right.isFolder)
        _ = try await table()
        press("return")
        try await until("the sheet goes") { controller.sheetModel == nil }
        try await quiet()
        XCTAssertEqual(text("to/letter.txt"), "the new letter")
        XCTAssertEqual(text("to/trip/day/one.txt"), "one")
        XCTAssertEqual(text("to/only.txt"), "only here")
        // It is one step back.
        controller.operations.undo()
        try await until("it is undone") { !exists("to/trip") && text("to/letter.txt") == "old" }
        try await quiet()
    }

    func testTheActivePaneIsWhereItComesFrom() async throws {
        try await prepare()
        controller.activate(1)
        let model = try await compare()
        XCTAssertEqual(model.course, .toLeft)
        XCTAssertEqual(lines(model), ["letter.txt", "only.txt <", "trip"])
        _ = try await table()
        press("escape")
        try await until("the sheet goes") { controller.sheetModel == nil && window.attachedSheet == nil }
        XCTAssertEqual(text("from/letter.txt"), "the new letter")
        XCTAssertFalse(exists("from/only.txt"))
    }

    func testTheKeysChangeWhatHappens() async throws {
        try await prepare()
        let model = try await compare()
        let list = try await table()
        XCTAssertEqual(list.selectedRowIndexes, [0])
        press("0")
        XCTAssertEqual(lines(model)[0], "letter.txt")
        press("left")
        XCTAssertEqual(lines(model)[0], "letter.txt <")
        list.selectRowIndexes([1], byExtendingSelection: false)
        // It is only at the right, so nothing can go there.
        press("right")
        XCTAssertEqual(lines(model)[1], "only.txt")
        press("delete")
        XCTAssertEqual(lines(model)[1], "only.txt x)")
        press("space")
        XCTAssertEqual(lines(model)[1], "only.txt")
        press("space")
        XCTAssertEqual(lines(model)[1], "only.txt <")
        // All at once; each gets what it can.
        press("home")
        press("shift+end", "delete")
        XCTAssertEqual(lines(model), ["letter.txt <", "only.txt x)", "trip x("])
        XCTAssertEqual(model.button, "Copy 1 File, Delete 2")
        press("cmd+a", "0")
        XCTAssertEqual(lines(model), ["letter.txt", "only.txt", "trip"])
        XCTAssertFalse(model.isPossible)
        press("return")
        XCTAssertNotNil(controller.sheetModel)
    }

    func testLinesThatAreChosenTogetherChangeTogether() async throws {
        try await prepare()
        let model = try await compare()
        let grid = ComparisonList(model)
        grid.show(model.comparison)
        XCTAssertEqual(grid.view.numberOfRows, 3)
        grid.view.selectRowIndexes([0, 1, 2], byExtendingSelection: false)
        grid.wishNext(2)
        XCTAssertEqual(lines(model)[2], "trip x(")
        XCTAssertEqual(lines(model)[0], "letter.txt x(")
        // One that is not chosen changes alone.
        grid.view.selectRowIndexes([0], byExtendingSelection: false)
        grid.wishNext(1)
        XCTAssertEqual(lines(model)[1], "only.txt <")
        XCTAssertEqual(lines(model)[0], "letter.txt x(")
        // Every part of a line can be drawn.
        for column in 0..<4 {
            let cell = try XCTUnwrap(grid.view.view(atColumn: column, row: 0, makeIfNecessary: true))
            cell.frame = NSRect(x: 0, y: 0, width: 200, height: 24)
            let picture = try XCTUnwrap(cell.bitmapImageRepForCachingDisplay(in: cell.bounds))
            cell.cacheDisplay(in: cell.bounds, to: picture)
            XCTAssertFalse(cell.accessibilityLabel()?.isEmpty ?? true)
        }
    }

    func testKindsAreShownAndHidden() async throws {
        try await prepare()
        let model = try await compare()
        XCTAssertEqual(model.comparison.state.count(.kinds), 0)
        model.show(.same, true)
        XCTAssertEqual(lines(model).count, 4)
        model.show(.onlyLeft, false)
        XCTAssertEqual(lines(model).count, 3)
        XCTAssertFalse(lines(model).joined().contains("trip"))
    }

    func testAMirrorMakesTheOtherSideTheSame() async throws {
        try await prepare()
        try fill("from/older.txt", "a", minutesAgo: 900)
        try fill("to/older.txt", "bb", minutesAgo: 10)
        let model = try await compare()
        model.isMirror = true
        XCTAssertEqual(lines(model), ["letter.txt >", "older.txt >", "only.txt x)", "trip >"])
        XCTAssertEqual(model.warning, "1 newer file will be replaced by an older one.")
        model.course = .bothWays
        XCTAssertFalse(model.canMirror)
        XCTAssertEqual(lines(model), ["letter.txt >", "older.txt <", "only.txt <", "trip >"])
        model.course = .toRight
        model.prepare()
        try await until("the sheet goes") { controller.sheetModel == nil }
        try await until("what is only there has gone") { !exists("to/only.txt") }
        try await quiet()
        XCTAssertEqual(text("to/older.txt"), "a")

        let again = try await compare()
        XCTAssertEqual(lines(again), [])
        XCTAssertEqual(again.message, "Both folders are the same, by names, sizes and dates")
        XCTAssertEqual(again.comparison.state.count(.same), 4)
        again.close()
        // One step for what was copied and one for what was deleted. Nothing of the test stays in the trash.
        for _ in 0..<2 {
            controller.operations.undo()
            try await quiet()
        }
        XCTAssertEqual(text("to/only.txt"), "only here")
        XCTAssertEqual(text("to/older.txt"), "bb")
        XCTAssertEqual(text("to/letter.txt"), "old")
        XCTAssertFalse(exists("to/trip"))
    }

    func testContentsAndNamesToLeaveOut() async throws {
        try await prepare()
        try fill("from/twin", "abc", minutesAgo: 0)
        try fill("to/twin", "abd", minutesAgo: 0)
        let model = try await compare()
        XCTAssertFalse(lines(model).contains("twin"))
        model.readsContents = true
        try await finished(model)
        XCTAssertTrue(lines(model).contains("twin"))
        model.without = "twin; tr*"
        try await until("they are left out") { lines(model) == ["letter.txt >", "only.txt"] }
    }

    func testWhatHasChangedMeanwhileIsAsked() async throws {
        try await prepare()
        let model = try await compare()
        try make("to/letter.txt", "somebody has just written this")
        model.prepare()
        try await until("it is asked") { window.attachedSheet?.attachedSheet != nil }
        XCTAssertFalse(exists("to/trip"))
        // Back: nothing has happened, and it can begin again.
        press("escape")
        try await until("the question goes") { window.attachedSheet?.attachedSheet == nil && model.isPossible }
        XCTAssertFalse(exists("to/trip"))
        var asked: Operations.PlanID = 0
        model.onConflicts = { plan, _ in asked = plan }
        model.prepare()
        try await until("it is asked again") { asked != 0 }
        let version = try XCTUnwrap(controller.operations.plan(asked)?.version)
        controller.operations.answerAll(asked, version: version, .skip)
        model.answered(true)
        try await until("the sheet goes") { controller.sheetModel == nil }
        try await until("the rest is copied") { exists("to/trip/day/one.txt") }
        try await quiet()
        XCTAssertEqual(text("to/letter.txt"), "somebody has just written this")
    }

    func testALineIsShownInItsPane() async throws {
        try await prepare()
        controller.activate(1)
        let model = try await compare()
        model.show(.left, "trip/day/one.txt")
        try await until("its folder is open") { names(controller.panes[0].table) == ["one.txt"] }
        XCTAssertNil(controller.sheetModel)
        XCTAssertEqual(controller.activeIndex, 0)
        try await until("the cursor is on it") { cursor == "one.txt" }
    }

    func testSomeFoldersCannotBeCompared() async throws {
        try await prepare()
        controller.panes[1].open(joined(root, "from"))
        try await opened()
        controller.commands.run("file.compare")
        XCTAssertNil(controller.sheetModel)
        XCTAssertNotNil(controller.bar.notice)
        // One inside of the other: the reason is where the lines would be.
        controller.panes[1].open(root)
        try await opened()
        controller.commands.run("file.compare")
        let model = try XCTUnwrap(controller.sheetModel as? ComparisonModel)
        try await until("it says why") { !model.comparison.problem.isEmpty }
        XCTAssertEqual(model.message, model.comparison.problem)
        XCTAssertFalse(model.isPossible)
        model.close()
    }
}
