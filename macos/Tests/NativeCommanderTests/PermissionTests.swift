import AppKit
import XCTest

@testable import NativeCommander

/// Who may do what with a file, and who uses a disk.
@MainActor
final class PermissionTests: WindowTestCase {
    private func mode(_ path: String) -> Int {
        let facts = try? FileManager.default.attributesOfItem(atPath: joined(root, path))
        return (facts?[.posixPermissions] as? Int) ?? -1
    }

    private func set(_ mode: Int, _ path: String) throws {
        try FileManager.default.setAttributes([.posixPermissions: mode], ofItemAtPath: joined(root, path))
    }

    private func ask(_ names: String...) async throws -> PermissionsModel {
        list.changeMarks { listing in
            listing.markAll(.none)
            names.compactMap(listing.find).forEach { listing.mark($0, true) }
        }
        XCTAssertTrue(controller.commands.run("file.permissions"))
        try await until("the window comes") { controller.permissions != nil }
        return try XCTUnwrap(controller.permissions)
    }

    func testTheyAreChangedAndComeBack() async throws {
        try set(0o644, "left/one.txt")
        try set(0o600, "left/two.txt")
        let one = try await ask("one.txt")
        XCTAssertEqual(one.on, 0o644)
        XCTAssertEqual(one.number, "644")
        XCTAssertEqual(one.letters, "rw-r--r--")
        XCTAssertEqual(one.about.user, NSUserName())
        XCTAssertFalse(one.canGo)
        // The others may not read it any more.
        one.toggle(PermissionsModel.bit(row: 2, column: 0))
        XCTAssertEqual(one.number, "640")
        XCTAssertTrue(one.canGo)
        one.go()
        XCTAssertNil(controller.permissions)
        try await quiet()
        XCTAssertEqual(mode("left/one.txt"), 0o640)
        press("cmd+z")
        try await quiet()
        XCTAssertEqual(mode("left/one.txt"), 0o644)

        // Two that are not alike: only what is clicked is changed.
        let both = try await ask("one.txt", "two.txt")
        XCTAssertEqual(both.what, "2 files")
        XCTAssertEqual(both.on, 0o600)
        XCTAssertEqual(both.mixed, 0o044)
        XCTAssertEqual(both.number, "")
        both.toggle(PermissionsModel.bit(row: 1, column: 1))
        XCTAssertEqual(both.on, 0o620)
        for _ in 0..<3 { both.toggle(PermissionsModel.bit(row: 2, column: 0)) }
        XCTAssertEqual(both.mixed, 0o044)
        XCTAssertFalse(both.result.isEmpty)
        both.go()
        try await quiet()
        XCTAssertEqual(mode("left/one.txt"), 0o664)
        XCTAssertEqual(mode("left/two.txt"), 0o620)
    }

    func testANumberIsAnExactMode() async throws {
        try set(0o755, "left/one.txt")
        try set(0o600, "left/two.txt")
        let model = try await ask("one.txt", "two.txt")
        model.type("6x4")
        XCTAssertEqual(model.number, "64")
        XCTAssertFalse(model.canGo)
        model.type("640")
        XCTAssertEqual(model.on, 0o640)
        XCTAssertEqual(model.change.take, 0o7137)
        model.go()
        try await quiet()
        XCTAssertEqual(mode("left/one.txt"), 0o640)
        XCTAssertEqual(mode("left/two.txt"), 0o640)
    }

    func testAFolderGivesItsPermissionsToWhatIsInIt() async throws {
        try set(0o600, "left/Alpha/deep.txt")
        try set(0o755, "left/Alpha")
        let model = try await ask("Alpha")
        XCTAssertEqual(model.thirdColumn, "Go in")
        model.isInside = true
        XCTAssertTrue(model.canGo)
        model.go()
        try await quiet()
        // But the text does not become a program.
        XCTAssertEqual(mode("left/Alpha/deep.txt"), 0o644)
        XCTAssertEqual(mode("left/Alpha"), 0o755)
        press("cmd+z")
        try await quiet()
        XCTAssertEqual(mode("left/Alpha/deep.txt"), 0o600)
        // Whoever takes away the way into a folder hears of it.
        let again = try await ask("Alpha")
        again.type("044")
        XCTAssertTrue(again.problem.contains("look into the folder"))
        again.onEnd()
        XCTAssertNil(controller.permissions)
    }

    func testOfALinkTheFileIsMeant() async throws {
        try set(0o644, "left/one.txt")
        try FileManager.default.createSymbolicLink(
            atPath: joined(left, "link"), withDestinationPath: "one.txt")
        try await until("it is there") { names().contains("link") }
        let model = try await ask("link")
        XCTAssertEqual(model.about.paths, [joined(left, "one.txt")])
        XCTAssertTrue(model.what.contains("“link”"))
        model.type("444")
        model.go()
        try await quiet()
        XCTAssertEqual(mode("left/one.txt"), 0o444)
    }

    func testTheInspectorLeadsThere() async throws {
        try set(0o644, "left/one.txt")
        list.setCursor("one.txt")
        XCTAssertTrue(controller.commands.run("view.inspector"))
        let access = { [self] () -> String? in
            guard case .file(let file) = controller.inspector.shown else { return nil }
            return controller.inspector.facts(of: file).first { $0.name == "Access" }?.value
        }
        try await until("it tells the permissions") { access() == "rw-r--r--  644" }
        controller.inspector.onPermissions(joined(left, "one.txt"))
        try await until("the window comes") { controller.permissions != nil }
        controller.permissions?.type("600")
        controller.permissions?.go()
        try await quiet()
        try await until("it tells the new ones") { access() == "rw-------  600" }
    }

    // MARK: Disks

    func testADiskThatIsInUseIsEjectedWhenNobodyUsesItAnyMore() async throws {
        let users = Users([DiskUser(name: "vlc", processes: 1, whose: .other)])
        let model = EjectModel("Stick", "/Volumes/Stick", ask: { _ in users.now })
        var (tries, ends) = (0, 0)
        model.onTry = { tries += 1 }
        model.onEnd = { ends += 1 }
        model.start(every: .milliseconds(20))
        try await until("the program is named") { model.users.map(\.title) == ["vlc"] }
        XCTAssertEqual(tries, 0)
        users.now = []
        try await until("it tries by itself") { tries == 1 }
        XCTAssertTrue(model.isTrying)
        model.stillInUse()
        // Now nobody is seen, so a person has to say it.
        try await Task.sleep(for: .milliseconds(100))
        XCTAssertEqual(tries, 1)
        model.tryAgain()
        XCTAssertEqual(tries, 2)
        model.end()
        XCTAssertEqual(ends, 1)
    }

    func testTheWindowSaysWhoUsesIt() async throws {
        controller.ejected("Stick", "/Volumes/No Such Stick", .inUse("It is in use."))
        XCTAssertNotNil(controller.ejecting)
        XCTAssertNotNil(window.attachedSheet)
        controller.ejected("Stick", "/Volumes/No Such Stick", .inUse("It is in use."))
        XCTAssertEqual(controller.ejecting?.isTrying, false)
        controller.ejected("Stick", "/Volumes/No Such Stick", nil)
        XCTAssertNil(controller.ejecting)
        try await until("the sheet is gone") { window.attachedSheet == nil }
    }

    func testNobodyStaysOnADiskThatIsGone() async throws {
        controller.active.newTab(joined(left, "Alpha"))
        try await opened()
        controller.active.enterTab(0)
        try await opened()
        // As if this folder were a disk.
        controller.ejected("left", left, nil)
        XCTAssertEqual(controller.active.tabs.map(\.folder), [NSHomeDirectory(), NSHomeDirectory()])
        XCTAssertEqual(controller.other.folder, right)
        XCTAssertFalse(isInside("/Volumes/Stick 2", disk: "/Volumes/Stick"))
        XCTAssertTrue(isInside("/Volumes/Stick/a", disk: "/Volumes/Stick"))
    }

    func testThisProgramIsFoundOnItsOwnDisk() throws {
        // It has files open where its settings are.
        var about = statfs()
        XCTAssertEqual(statfs(root, &about), 0)
        let mounted = withUnsafeBytes(of: about.f_mntonname) {
            String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self)
        }
        XCTAssertTrue(DiskUser.all(on: mounted).contains { $0.whose == .ours }, mounted)
    }
}

private final class Users: @unchecked Sendable {
    private let lock = NSLock()
    private var users: [DiskUser]

    init(_ users: [DiskUser]) { self.users = users }

    var now: [DiskUser] {
        get { lock.withLock { users } }
        set { lock.withLock { users = newValue } }
    }
}
