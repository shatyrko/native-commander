import AppKit
import XCTest

@testable import NativeCommander

/// The window with everything that was done.
@MainActor
final class HistoryTests: WindowTestCase {
    private func show() throws -> HistoryModel {
        XCTAssertTrue(controller.commands.run("edit.history"))
        return try XCTUnwrap(controller.historyWindow).model
    }

    private func titles(_ model: HistoryModel) -> [String] {
        model.days.flatMap(\.steps).map { Texts.title(of: $0) }
    }

    func testAnyStepCanBeUndone() async throws {
        XCTAssertNil(controller.operations.makeFolder(in: left, "First"))
        try await quiet()
        XCTAssertNil(controller.operations.makeFolder(in: left, "Second"))
        try await quiet()
        controller.rename(joined(left, "one.txt"), to: "new.txt", in: controller.active)
        try await quiet()

        let model = try show()
        XCTAssertEqual(
            titles(model),
            ["Renamed “one.txt” to “new.txt”", "Created folder “Second”", "Created folder “First”"])
        XCTAssertEqual(model.days.map(\.title), ["Today"])
        XCTAssertEqual(model.chosen, model.days[0].steps[0].id)
        XCTAssertTrue(HistoryModel.place(of: model.days[0].steps[1]).hasSuffix("left"))

        // The oldest one, and the others stay.
        let first = model.days[0].steps[2]
        XCTAssertEqual(first.state, .canUndo)
        model.undo(first)
        try await quiet()
        XCTAssertFalse(exists("left/First"))
        XCTAssertTrue(exists("left/Second") && exists("left/new.txt"))
        model.look()
        XCTAssertEqual(model.step(first.id)?.state, .canRedo)
        model.redo(try XCTUnwrap(model.step(first.id)))
        try await quiet()
        XCTAssertTrue(exists("left/First"))
    }

    func testTheMenuMeansTheChosenStep() async throws {
        XCTAssertNil(controller.operations.makeFolder(in: left, "First"))
        try await quiet()
        XCTAssertNil(controller.operations.makeFolder(in: left, "Second"))
        try await quiet()
        let model = try show()
        let history = try XCTUnwrap(controller.historyWindow)
        model.chosen = model.days[0].steps[1].id
        let undo = NSMenuItem(title: "Undo", action: #selector(HistoryWindow.undo(_:)), keyEquivalent: "")
        XCTAssertTrue(history.validateMenuItem(undo))
        XCTAssertEqual(undo.title, "Undo Selected Step")
        history.undo(nil)
        try await quiet()
        XCTAssertFalse(exists("left/First"))
        XCTAssertTrue(exists("left/Second"))
        model.look()
        XCTAssertFalse(history.validateMenuItem(undo))
        history.redo(nil)
        try await quiet()
        XCTAssertTrue(exists("left/First"))
    }

    func testItIsSearchedAndLeadsToTheFolder() async throws {
        XCTAssertNil(controller.operations.makeFolder(in: right, "First"))
        try await quiet()
        XCTAssertNil(controller.operations.makeFolder(in: left, "Second"))
        try await quiet()
        let model = try show()
        model.filter = "fir"
        XCTAssertEqual(titles(model), ["Created folder “First”"])
        XCTAssertEqual(model.chosen, model.days[0].steps[0].id)
        model.open(model.days[0].steps[0])
        try await until("it is shown") {
            controller.active.folder == right && cursor == joined(right, "First")
        }
        XCTAssertEqual(controller.historyWindow?.isVisible, false)
        model.filter = "nothing like this"
        XCTAssertTrue(model.days.isEmpty && !model.isEmpty)
    }

    func testItSurvivesARestart() async throws {
        XCTAssertNil(controller.operations.makeFolder(in: left, "First"))
        try await quiet()
        close()
        try start(folders: true)
        try await opened()
        let model = try show()
        XCTAssertEqual(titles(model), ["Created folder “First”"])
        model.undo(model.days[0].steps[0])
        try await quiet()
        XCTAssertFalse(exists("left/First"))
    }
}
