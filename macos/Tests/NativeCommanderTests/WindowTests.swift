import AppKit
import XCTest

@testable import NativeCommander

@MainActor
final class WindowTests: WindowTestCase {
    func testBothFoldersAreShownFoldersFirst() {
        XCTAssertEqual(names(), ["Alpha", "beta", "one.txt", "three.jpg", "two.txt"])
        XCTAssertEqual(controller.other.folder, right)
        XCTAssertEqual(names(controller.other.table), [])
        XCTAssertEqual(window.title, "left")
        XCTAssertTrue(window.firstResponder === list.tableView)
    }

    func testTheCursorGoesWithTheKeysAndIntoFolders() async throws {
        XCTAssertEqual(cursor, "Alpha")
        press("return")
        try await opened()
        XCTAssertEqual(controller.active.folder, joined(left, "Alpha"))
        XCTAssertEqual(names(), ["inside", "deep.txt"])
        press("cmd+up")
        try await opened()
        XCTAssertEqual(controller.active.folder, left)
        XCTAssertEqual(cursor, "Alpha")
        press("cmd+[")
        try await opened()
        XCTAssertEqual(controller.active.folder, joined(left, "Alpha"))
        press("delete")
        try await opened()
        XCTAssertEqual(controller.active.folder, left)
    }

    func testOnlyTheLastFolderIsShown() async throws {
        controller.active.open(joined(left, "Alpha"))
        controller.active.open(joined(left, "beta"))
        controller.active.open(right)
        try await opened()
        XCTAssertEqual(list.folder, right)
        XCTAssertEqual(names(), [])
    }

    func testAFolderThatCannotBeReadSaysSo() async throws {
        controller.active.open(joined(left, "nothing"))
        try await opened()
        XCTAssertNil(list.listing)
        let message = try XCTUnwrap(controller.active.view.shownMessage)
        XCTAssertTrue(message.contains("nothing"), message)
        XCTAssertTrue(controller.active.canGoBack)
    }

    func testTabGoesToTheOtherPane() {
        press("tab")
        XCTAssertEqual(controller.activeIndex, 1)
        XCTAssertTrue(window.firstResponder === controller.panes[1].table.tableView)
        XCTAssertTrue(controller.panes[1].view.isActive)
        XCTAssertFalse(controller.panes[0].view.isActive)
        press("tab")
        XCTAssertEqual(controller.activeIndex, 0)
    }

    func testTheCursorAndTheSelectionSurviveSorting() {
        controller.mark(pattern: "*.txt", marked: true)
        XCTAssertEqual(marked(), ["one.txt", "two.txt"])
        list.sort(by: .size, ascending: false)
        XCTAssertEqual(names(), ["Alpha", "beta", "two.txt", "three.jpg", "one.txt"])
        XCTAssertEqual(marked(), ["two.txt", "one.txt"])
        XCTAssertEqual(list.tableView.selectedRowIndexes, [2, 4])
    }

    func testTheFilterIsForBothPanes() async throws {
        try make("right/two.txt")
        try make("right/other")
        try await until("the new files are shown") { names(controller.other.table).count == 2 }
        controller.filterText = "two"
        XCTAssertEqual(names(), ["two.txt"])
        XCTAssertEqual(names(controller.other.table), ["two.txt"])
        press("escape")
        XCTAssertEqual(controller.filterText, "")
        XCTAssertEqual(names().count, 5)
    }

    func testHiddenFilesAppearOnDemand() {
        XCTAssertFalse(names().contains(".hidden"))
        press("shift+cmd+.")
        XCTAssertTrue(names().contains(".hidden"))
        XCTAssertTrue(store.settings.hiddenShown)
    }

    func testAFolderOpensInItsPlace() async throws {
        press("right")
        try await until("the folder is open") { names().contains("deep.txt") }
        XCTAssertEqual(
            names(), ["Alpha", "inside", "deep.txt", "beta", "one.txt", "three.jpg", "two.txt"])
        XCTAssertEqual(cursor, "Alpha")
        try make("left/Alpha/new.txt")
        try await until("the new file is shown") { names().contains("new.txt") }
        press("left")
        XCTAssertEqual(names().count, 5)
    }

    func testTheFolderFollowsTheDisk() async throws {
        XCTAssertTrue(list.setCursor("three.jpg"))
        try make("left/aaa.txt")
        try await until("the new file is shown") { names().contains("aaa.txt") }
        XCTAssertEqual(cursor, "three.jpg")
        try FileManager.default.removeItem(atPath: joined(left, "aaa.txt"))
        try await until("the file is gone") { !names().contains("aaa.txt") }
        XCTAssertEqual(cursor, "three.jpg")
    }

    func testTypingFindsANameAndNotACommand() {
        type("tw")
        XCTAssertEqual(cursor, "two.txt")
        XCTAssertTrue(exists("left/two.txt"))
    }

    func testTabsOpenCloseAndComeBack() async throws {
        press("cmd+t")
        try await opened()
        XCTAssertEqual(controller.active.tabs.count, 2)
        controller.active.open(right)
        try await opened()
        press("cmd+w")
        try await opened()
        XCTAssertEqual(controller.active.tabs.count, 1)
        XCTAssertEqual(controller.active.folder, left)
        press("shift+cmd+t")
        try await opened()
        XCTAssertEqual(controller.active.folder, right)
    }

    func testTheNextStartShowsTheSame() async throws {
        controller.active.newTab(joined(left, "Alpha"))
        controller.other.open(joined(left, "beta"))
        controller.other.table.sort(by: .size, ascending: false)
        try await opened()
        controller.activate(1)
        controller.rearrange { arrangement in
            let area = CGRect(x: 0, y: 0, width: 1000, height: 500)
            let border = arrangement.borders(in: area, gap: 0, least: 1)[0]
            arrangement.drag(border, to: CGPoint(x: 300, y: 0), in: area, gap: 0, least: 1)
        }
        let arrangement = controller.arrangement
        close()
        try start(folders: false)
        try await opened()
        XCTAssertEqual(controller.panes[0].tabs.map(\.folder), [left, joined(left, "Alpha")])
        XCTAssertEqual(controller.panes[0].folder, joined(left, "Alpha"))
        XCTAssertEqual(controller.panes[1].folder, joined(left, "beta"))
        XCTAssertEqual(controller.panes[1].table.sortColumn, .size)
        XCTAssertFalse(controller.panes[1].table.isAscending)
        XCTAssertEqual(controller.activeIndex, 1)
        XCTAssertEqual(controller.arrangement, arrangement)
        XCTAssertEqual(arrangement.groups.map(\.share), [0.6, 1.4])
    }

    func testADamagedSettingsFileIsKeptAside() async throws {
        close()
        let file = "settings/settings.json"
        try make(file, "{ damaged")
        try start()
        try await opened()
        XCTAssertEqual(store.settings.textSize, Settings().textSize)
        XCTAssertEqual(text(file + ".broken"), "{ damaged")
    }

    func testOnePaneShowsTheActiveOne() {
        press("tab")
        press("shift+cmd+1")
        XCTAssertTrue(controller.panes[0].view.isHidden)
        XCTAssertFalse(controller.panes[1].view.isHidden)
        press("tab")
        XCTAssertFalse(controller.panes[0].view.isHidden)
        press("shift+cmd+1")
        XCTAssertFalse(controller.panes[1].view.isHidden)
    }

    func testPanesCanChangePlaces() {
        press("ctrl+cmd+u")
        XCTAssertEqual(controller.panes.map(\.folder), [right, left])
        XCTAssertEqual(controller.active.folder, left)
    }

    func testNoKeyBelongsToTwoCommands() {
        var owners: [Key: String] = [:]
        for command in controller.commands.all {
            for key in command.usualKeys {
                XCTAssertNil(owners[key], "\(key.symbols): \(command.id) and \(owners[key] ?? "")")
                owners[key] = command.id
            }
        }
        XCTAssertGreaterThan(owners.count, 60)
    }

    func testEveryCommandIsInTheMenuBar() throws {
        func ids(_ menu: NSMenu) -> [String] {
            menu.items.flatMap { item in
                ((item as? CommandItem).map { [$0.command.id] } ?? []) + (item.submenu.map(ids) ?? [])
            }
        }
        let there = ids(try XCTUnwrap(NSApplication.shared.mainMenu))
        XCTAssertEqual(Set(there), Set(controller.commands.all.map(\.id)))
        XCTAssertEqual(there.count, Set(there).count)
    }

    func testKeysCanBeChanged() {
        store.settings.keys["pane.swap"] = ["cmd+k"]
        press("cmd+k")
        XCTAssertEqual(controller.panes[0].folder, right)
        press("ctrl+cmd+u")
        XCTAssertEqual(controller.panes[0].folder, right)
        let model = KeysModel(store: store, commands: controller.commands)
        let refresh = controller.commands["go.refresh"]!
        model.set(refresh, 0, Key("cmd+k")!)
        XCTAssertEqual(store.settings.keys["pane.swap"], [])
        XCTAssertEqual(model.keys(of: refresh).map(\.text), ["cmd+k"])
        model.reset()
        XCTAssertEqual(model.keys(of: refresh), refresh.usualKeys)
    }

    func testAFewLettersLeadToAFolder() async throws {
        controller.active.open(joined(left, "Alpha"))
        try await opened()
        controller.active.open(right)
        try await opened()
        press("shift+cmd+g")
        let palette = try XCTUnwrap(controller.palette)
        palette.text = "alp"
        XCTAssertEqual(palette.items.first?.title, "Alpha")
        palette.runSelected()
        try await opened()
        XCTAssertEqual(controller.active.folder, joined(left, "Alpha"))
    }

    func testTheListOfCommandsFindsAndRuns() throws {
        press("shift+cmd+p")
        let palette = try XCTUnwrap(controller.palette)
        palette.text = "swap pan"
        XCTAssertEqual(palette.items.first?.title, "Swap Panes")
        palette.runSelected()
        XCTAssertEqual(controller.panes[0].folder, right)
    }

    func testThePathIsCopied() {
        XCTAssertTrue(list.setCursor("one.txt"))
        press("opt+cmd+c")
        XCTAssertEqual(NSPasteboard.general.string(forType: .string), joined(left, "one.txt"))
    }

    func testAnUnknownSettingDoesNoHarm() throws {
        let text = #"{"textSize": 15, "mode": "purple", "somethingNew": [1, 2]}"#
        let settings = try JSONDecoder().decode(Settings.self, from: Data(text.utf8))
        XCTAssertEqual(settings.textSize, 15)
        XCTAssertEqual(settings.mode, .auto)
    }

    func testKeysHaveNamesAndSigns() {
        XCTAssertEqual(Key("shift+cmd+n")?.symbols, "⇧⌘N")
        XCTAssertEqual(Key("cmd+shift+n"), Key("shift+cmd+n"))
        XCTAssertEqual(Key("cmd++")?.name, "+")
        XCTAssertNil(Key("cmd+nonsense"))
    }

    func testPathsAreTakenApart() {
        XCTAssertEqual(nameOf("/a/b"), "b")
        XCTAssertEqual(parentOf("/a"), "/")
        XCTAssertEqual(joined("/", "a"), "/a")
        XCTAssertEqual(inside(of: "/a", "/a/b/c"), "b/c")
        XCTAssertNil(inside(of: "/a", "/ab"))
        XCTAssertEqual(typedPath("../x", from: "/a/b"), "/a/x")
        XCTAssertEqual(typedPath("~", from: "/"), NSHomeDirectory())
        XCTAssertEqual(typedPath("/private/var//./x/..", from: "/"), "/private/var")
        XCTAssertEqual(typedPath("/..", from: "/a"), "/")
        XCTAssertEqual(nameParts("a.tar.gz").base, "a.tar")
        XCTAssertEqual(nameParts(".profile").base, ".profile")
    }
}
