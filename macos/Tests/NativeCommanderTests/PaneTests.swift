import AppKit
import XCTest

@testable import NativeCommander

/// Three and four panes, the destination, walking in step, and Workspaces.
@MainActor
final class PaneTests: WindowTestCase {
    private var folders: [String] { controller.panes.map(\.folder) }

    func testAPaneIsAddedAndRemoved() async throws {
        press("ctrl+cmd+n")
        try await opened()
        XCTAssertEqual(folders, [left, right, left])
        XCTAssertEqual(controller.activeIndex, 2)
        XCTAssertEqual(names(), names(controller.panes[0].table))
        // Files go back to where the person came from.
        XCTAssertEqual(controller.other.folder, left)
        XCTAssertTrue(controller.panes[0].view.isDestination)
        press("ctrl+cmd+w")
        XCTAssertEqual(folders, [left, right])
        XCTAssertEqual(controller.activeIndex, 1)
        XCTAssertFalse(controller.panes[0].view.isDestination)
        press("ctrl+cmd+w")
        XCTAssertEqual(folders, [left])
        XCTAssertTrue(controller.other === controller.active)
        XCTAssertFalse(controller.commands.run("pane.remove"))
        press("ctrl+cmd+n", "ctrl+cmd+n", "ctrl+cmd+n")
        XCTAssertEqual(controller.panes.count, 4)
        XCTAssertFalse(controller.commands.run("pane.add"))
        try await opened()
    }

    func testTabGoesAroundAndNumbersGoToAPane() async throws {
        press("ctrl+cmd+n")
        try await opened()
        press("tab")
        XCTAssertEqual(controller.activeIndex, 0)
        XCTAssertTrue(window.firstResponder === controller.panes[0].table.tableView)
        press("shift+tab")
        XCTAssertEqual(controller.activeIndex, 2)
        press("ctrl+2")
        XCTAssertEqual(controller.activeIndex, 1)
        press("opt+f1")
        XCTAssertEqual(controller.activeIndex, 0)
        press("ctrl+3")
        XCTAssertEqual(controller.activeIndex, 2)
    }

    func testTheDestinationCanBeChosen() async throws {
        press("ctrl+cmd+n")
        try await opened()
        press("ctrl+1")
        controller.panes[2].open(joined(left, "beta"))
        try await opened()
        XCTAssertEqual(controller.destinationIndex, 2)
        press("ctrl+cmd+r")
        XCTAssertEqual(controller.destinationIndex, 1)
        press("ctrl+cmd+r")
        XCTAssertEqual(controller.destinationIndex, 2)
        XCTAssertEqual(controller.panes.map(\.view.isDestination), [false, false, true])
        list.setCursor("one.txt")
        press("f5")
        try await quiet()
        XCTAssertTrue(exists("left/beta/one.txt"))
        XCTAssertFalse(exists("right/one.txt"))
    }

    func testPanesWalkInStep() async throws {
        try make(folder: "right/Alpha/inside")
        press("ctrl+cmd+y")
        controller.active.open(joined(left, "Alpha"))
        try await until("the other pane follows") { folders[1] == joined(right, "Alpha") }
        // Two steps at once.
        controller.active.open(joined(left, "Alpha/inside"))
        controller.active.goUp()
        try await until("it goes on") { folders[1] == joined(right, "Alpha") && !controller.panes[1].isReading }
        controller.active.goUp()
        try await until("it goes up") { folders[1] == right }
        // There is no such folder.
        controller.active.open(joined(left, "beta"))
        try await opened()
        try await Task.sleep(for: .milliseconds(100))
        XCTAssertEqual(folders, [joined(left, "beta"), right])
    }

    func testAWorkspaceKeepsTheView() async throws {
        press("opt+cmd+3")
        try await opened()
        XCTAssertEqual(controller.panes.count, 3)
        XCTAssertEqual(Set(folders), [NSHomeDirectory()])
        // The view before is only one key away.
        press("ctrl+cmd+delete")
        try await opened()
        XCTAssertEqual(folders, [left, right])
        press("ctrl+cmd+h")
        controller.panes[1].view.tint = "Green"
        controller.saveWorkspace("Work")
        XCTAssertEqual(store.settings.workspaces.map(\.name), ["Work"])
        XCTAssertEqual(store.settings.workspaces[0].view.panes.map(\.tabs.count), [1, 1])

        press("opt+cmd+4")
        try await opened()
        XCTAssertEqual(controller.panes.count, 4)
        controller.choose(.open(0))
        try await opened()
        XCTAssertEqual(folders, [left, right])
        XCTAssertTrue(controller.arrangement.looksLike(.stacked(2)))
        XCTAssertEqual(controller.panes[1].view.tint, "Green")

        controller.choose(.delete(0))
        XCTAssertTrue(store.settings.workspaces.isEmpty)
        controller.bar.notice?.undo?()
        XCTAssertEqual(store.settings.workspaces.map(\.name), ["Work"])
    }

    func testFourPanesComeBackAtTheNextStart() async throws {
        press("ctrl+cmd+n", "ctrl+cmd+n")
        controller.rearrange { $0.turn() }
        controller.panes[2].open(joined(left, "beta"))
        controller.panes[2].view.tint = "Blue"
        controller.isInStep = true
        try await opened()
        press("ctrl+3")
        close()
        try start(folders: false)
        try await opened()
        XCTAssertEqual(folders, [left, right, joined(left, "beta"), left])
        XCTAssertTrue(controller.arrangement.looksLike(.stacked(4)))
        XCTAssertEqual(controller.activeIndex, 2)
        XCTAssertEqual(controller.destinationIndex, 3)
        XCTAssertEqual(controller.active.view.tint, "Blue")
        XCTAssertTrue(controller.isInStep)
    }

    func testTheLayoutsOpenAndClose() {
        press("opt+cmd+0")
        XCTAssertEqual(controller.layouts?.isShown, true)
        press("opt+cmd+0")
        controller.choose(.arrangement(.beside(1)))
        XCTAssertEqual(controller.panes.count, 1)
        XCTAssertTrue(controller.commands["layout.two"]?.isOn?() == false)
    }
}
