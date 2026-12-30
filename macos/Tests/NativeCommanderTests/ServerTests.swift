import AppKit
import XCTest

@testable import NativeCommander

/// Servers: their addresses, and what the window does with them. No test connects a real one.
@MainActor
final class ServerTests: WindowTestCase {
    private var asked: [URL] = []
    private var answer: (@MainActor (Servers.Outcome) -> Void)?

    private func prepare() {
        controller.connectServer = { [weak self] in
            self?.asked.append($0)
            self?.answer = $1
        }
    }

    private func understood(_ typed: String) -> String {
        do throws(Servers.Problem) {
            return try Servers.understood(typed)
        } catch {
            return "! " + error.message
        }
    }

    private var entries: [Sidebar.Entry] { controller.sidebar.entries.filter { $0.server != nil } }

    func testWhatPeopleTypeIsUnderstood() {
        let addresses = [
            ("attic/films", "smb://attic/films"), ("  smb://me@attic/films/ ", "smb://me@attic/films"),
            ("\\\\attic\\my films", "smb://attic/my%20films"), ("smb://attic", "smb://attic"),
            ("smb://me:secret@attic/films", "smb://me@attic/films"), ("CIFS://attic:4450/a", "smb://attic:4450/a"),
            ("davs://cloud.example/me", "https://cloud.example/me"),
            ("https://cloud.example/a%20b", "https://cloud.example/a%20b"),
            ("attic:/films", "nfs://attic/films"), ("nfs://attic/films", "nfs://attic/films"),
            ("smb://[::1]:4450/a", "smb://[::1]:4450/a"),
        ]
        for (typed, address) in addresses { XCTAssertEqual(understood(typed), address, typed) }
        let wrong = ["", "  ", "sftp://attic", "me@attic:/films", "gopher://attic", "smb://", "a b/c", "attic:99999/a"]
        for typed in wrong {
            XCTAssertTrue(understood(typed).hasPrefix("! "), typed)
        }
        XCTAssertEqual(Servers.name(of: "smb://me@attic/my%20films"), "my films on attic")
        XCTAssertEqual(Servers.name(of: "smb://attic"), "attic")
    }

    func testAConnectedServerIsFoundAgain() {
        let same = [
            ("smb://attic/films", "smb://me@attic/films"), ("smb://attic", "smb://me@attic/films"),
            ("smb://attic/Films", "smb://attic._smb._tcp.local/films"), ("smb://attic.local/a", "smb://ATTIC/a"),
            ("https://cloud.example/me", "https://cloud.example/me/"),
        ]
        for (address, mounted) in same { XCTAssertTrue(Servers.isSame(address, mounted: mounted), address) }
        let different = [
            ("smb://attic/films", "smb://attic/music"), ("smb://attic/films", "smb://cellar/films"),
            ("nfs://attic/films", "smb://attic/films"), ("nfs://attic/Films", "nfs://attic/films"),
        ]
        for (address, mounted) in different { XCTAssertFalse(Servers.isSame(address, mounted: mounted), address) }
    }

    func testWhatMacosAnswersIsUnderstood() {
        func isFailed(_ status: Int32) -> Bool {
            guard case .failed(let reason) = Servers.outcome(status, []) else { return false }
            return reason.hasSuffix(".") || reason.hasSuffix("?")
        }
        if case .connected(let places) = Servers.outcome(0, ["/Volumes/films"]) {
            XCTAssertEqual(places, ["/Volumes/films"])
        } else {
            XCTFail("not connected")
        }
        guard case .cancelled = Servers.outcome(-128, []) else { return XCTFail("not cancelled") }
        for status: Int32 in [-5998, -5999, ENOENT, ETIMEDOUT, EAUTH, EIO, -1] {
            XCTAssertTrue(isFailed(status), "\(status)")
        }
    }

    func testAServerIsConnectedAndKept() async throws {
        prepare()
        press("cmd+k")
        let model = try XCTUnwrap(controller.sheetModel as? ConnectModel)
        model.address = "sftp://attic"
        model.connect()
        XCTAssertFalse(model.problem.isEmpty)
        XCTAssertTrue(asked.isEmpty)
        model.address = "me@attic/films"
        XCTAssertEqual(model.problem, "")
        model.connect()
        XCTAssertEqual(asked.map(\.absoluteString), ["smb://me@attic/films"])
        try await until("the sheet has gone") { window.attachedSheet == nil }
        XCTAssertEqual(store.settings.servers, [Server(address: "smb://me@attic/films")])
        XCTAssertEqual(entries.map(\.title), ["films on attic"])
        XCTAssertEqual(entries[0].path, "")
        // It is already on its way.
        controller.sidebar.open(entries[0])
        XCTAssertEqual(asked.count, 1)

        // The system would put it into /Volumes.
        try make("films/one.mkv", "x")
        answer?(.connected([joined(root, "films")]))
        try await until("its folder is open") { names() == ["one.mkv"] }

        controller.sidebar.open(entries[0])
        XCTAssertEqual(asked.count, 2)
        answer?(.cancelled)
        XCTAssertNil(window.attachedSheet)

        controller.sidebar.open(entries[0])
        answer?(.failed("It is off."))
        let again = try XCTUnwrap(controller.sheetModel as? ConnectModel)
        XCTAssertEqual(again.address, "smb://me@attic/films")
        XCTAssertEqual(again.problem, "It is off.")
        press("escape")
        try await until("the sheet has gone again") { window.attachedSheet == nil }

        let menu = controller.placeMenu(entries[0])
        XCTAssertEqual(
            menu.items.map(\.title), ["Connect", "Copy Address", "", "Rename in Sidebar…", "Remove from Sidebar"])
        menu.performActionForItem(at: 4)
        XCTAssertTrue(store.settings.servers.isEmpty)
        XCTAssertTrue(entries.isEmpty)
    }
}
