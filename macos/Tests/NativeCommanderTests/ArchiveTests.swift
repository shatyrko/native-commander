import AppKit
import XCTest

@testable import NativeCommander

/// Archives: looking into them, taking files out, and making new ones.
@MainActor
final class ArchiveTests: WindowTestCase {
    private var trip: String { joined(left, "trip.zip") }

    /// Packs what `names` say, seen from the folder of the test, and waits for the archive.
    private func pack(
        _ archive: String, _ names: [String], password: String = "", format: PackModel.Format = .zip,
        replace: Bool = false
    ) async throws {
        var problem = ""
        let job = controller.operations.pack(
            names.map { joined(root, $0) }, into: joined(root, parentOf(archive)), name: nameOf(archive),
            password: password, format: format.rawValue, level: 1, replace: replace, problem: &problem)
        XCTAssertNotEqual(job, 0, problem)
        try await quiet()
        XCTAssertTrue(exists(archive))
    }

    /// An archive with a text and a folder in it, at the left.
    private func makeTrip(password: String = "") async throws {
        for folder in ["trip/days"] { try make(folder: folder) }
        try make("trip/notes.txt", "pack the tent")
        try make("trip/days/first.txt", "rain")
        try make("trip/days/second.txt", "sun")
        try await pack("left/trip.zip", ["trip/notes.txt", "trip/days"], password: password)
        try await until("the archive is in the list") { list.setCursor("trip.zip") }
    }

    private func shows(_ expected: [String], file: StaticString = #filePath, line: UInt = #line) async throws {
        try await until("the list shows \(expected), not \(names())", file: file, line: line) {
            !controller.active.isReading && names() == expected
        }
    }

    private func goInside() async throws {
        press("return")
        try await shows(["days", "notes.txt"])
    }

    private func enter(
        _ password: String, file: StaticString = #filePath, line: UInt = #line
    ) async throws {
        try await until("the password is asked for", file: file, line: line) {
            controller.passwordSheet != nil
        }
        controller.passwordSheet?.password = password
        controller.passwordSheet?.check()
    }

    private func arrives(
        _ path: String, _ contents: String, file: StaticString = #filePath, line: UInt = #line
    ) async throws {
        try await until("\(path) is there", file: file, line: line) { text(path) == contents }
        try await quiet(file: file, line: line)
    }

    private var said: String? { controller.bar.notice?.text }

    // MARK: Looking into them

    func testReturnGoesInsideAndTheWayBack() async throws {
        try await makeTrip()
        try await goInside()
        XCTAssertEqual(controller.active.folder, trip)
        XCTAssertEqual(controller.active.archive, trip)
        XCTAssertEqual(window.title, "trip.zip")
        XCTAssertEqual(window.representedURL.map(Paths.of) ?? trip, trip)
        list.setCursor("days")
        press("return")
        try await shows(["first.txt", "second.txt"])
        press("cmd+up")
        try await shows(["days", "notes.txt"])
        XCTAssertEqual(cursor, "days")
        press("cmd+up")
        try await until("the folder is back") { cursor == "trip.zip" && !controller.active.isReading }
        XCTAssertEqual(controller.active.archive, "")
        press("cmd+[")
        try await shows(["days", "notes.txt"])
    }

    func testAPathLeadsInsideAndATabRemembersIt() async throws {
        try await makeTrip()
        controller.active.open(joined(trip, "days"))
        try await shows(["first.txt", "second.txt"])
        let state = controller.active.state()
        controller.active.open(right)
        try await shows([])
        controller.active.restore(state, folder: nil)
        try await shows(["first.txt", "second.txt"])
    }

    func testAFolderInAnArchiveOpensInItsPlace() async throws {
        try await makeTrip()
        try await goInside()
        list.setCursor("days")
        press("right")
        try await shows(["days", "first.txt", "second.txt", "notes.txt"])
    }

    func testAnArchiveCanGoToItsProgramInstead() async throws {
        try await makeTrip()
        store.settings.archivesOpened = false
        var opened: [String] = []
        controller.active.onOpenFile = { opened.append($0) }
        press("return")
        XCTAssertEqual(opened, [trip])
        // The other way is still there.
        controller.commands.run("go.inside")
        try await shows(["days", "notes.txt"])
    }

    func testANewArchiveInPlaceOfTheOldOneIsSeen() async throws {
        try await makeTrip()
        try await goInside()
        try make("trip/more.txt", "more")
        try await pack("left/trip.zip", ["trip/more.txt"], replace: true)
        try await shows(["more.txt"])
    }

    func testThePreviewShowsACopy() async throws {
        try await makeTrip()
        try await goInside()
        list.setCursor("notes.txt")
        controller.showPreview(true)
        let model = controller.preview
        func copy() -> String? { if case .at(let path) = model.contents { path } else { nil } }
        try await until("there is a copy") {
            copy().flatMap { try? String(contentsOfFile: $0, encoding: .utf8) } == "pack the tent"
        }
        guard case .file(let facts) = model.shown else { return XCTFail("\(model.shown)") }
        XCTAssertTrue(facts.isPacked && facts.exists && !facts.isFolder)
        XCTAssertEqual(facts.size, 13)
        XCTAssertFalse(model.facts(of: facts).contains { $0.name == "Access" })
        XCTAssertEqual(copy().map(nameOf), "notes.txt")
        list.setCursor("days")
        try await until("the folder is shown") {
            if case .file(let facts) = model.shown { facts.isFolder && facts.path.hasSuffix("/days") } else { false }
        }
        XCTAssertNil(model.digest)
    }

    // MARK: Taking files out

    func testFilesAreCopiedOut() async throws {
        try await makeTrip()
        try await goInside()
        press("cmd+a", "f5")
        try await arrives("right/notes.txt", "pack the tent")
        XCTAssertEqual(text("right/days/second.txt"), "sun")
        XCTAssertTrue(FileManager.default.isWritableFile(atPath: joined(right, "notes.txt")))
    }

    func testWithASinglePaneTheyGoBesideTheArchive() async throws {
        try await makeTrip()
        controller.removePane(1)
        try await goInside()
        list.setCursor("notes.txt")
        press("f5")
        try await until("the plan is shown") { controller.sheet?.plan?.state == .ready }
        XCTAssertEqual(controller.sheet?.folder, left)
        controller.sheet?.go()
        try await arrives("left/notes.txt", "pack the tent")
    }

    func testALockedArchiveAsksForItsPassword() async throws {
        try await makeTrip(password: "secret")
        store.settings.askBeforeCopy = true
        try await goInside()
        list.setCursor("notes.txt")
        press("f5")
        try await until("the plan is shown") { controller.sheet?.plan?.state == .ready }
        controller.sheet?.go()
        try await enter("wrong")
        // The question stays until the password fits.
        try await until("it says no") { controller.passwordSheet?.problem.isEmpty == false }
        XCTAssertFalse(exists("right/notes.txt"))
        try await enter("secret")
        try await arrives("right/notes.txt", "pack the tent")
        try await until("all questions are gone") { window.attachedSheet == nil }
        // It is not asked for a second time.
        store.settings.askBeforeCopy = false
        list.setCursor("days")
        press("f5")
        try await arrives("right/days/first.txt", "rain")
        XCTAssertNil(controller.passwordSheet)
    }

    func testAQuietStartAsksToo() async throws {
        try await makeTrip(password: "secret")
        try await goInside()
        list.setCursor("notes.txt")
        press("f5")
        try await until("the password is asked for") { controller.passwordSheet != nil }
        controller.passwordSheet?.end(.cancelled)
        try await until("the question is gone") { window.attachedSheet == nil && controller.quiet.isEmpty }
        XCTAssertFalse(exists("right/notes.txt"))
        press("f5")
        try await enter("secret")
        try await arrives("right/notes.txt", "pack the tent")
    }

    func testNothingInsideCanBeChanged() async throws {
        try await makeTrip()
        try await goInside()
        list.setCursor("notes.txt")
        let refusal = "Files inside an archive cannot be changed"
        for key in ["f2", "f6", "f7", "f8", "shift+f8", "opt+f5"] {
            controller.bar.say("nothing yet")
            press(key)
            XCTAssertEqual(said, refusal, key)
            XCTAssertNil(window.attachedSheet, key)
            XCTAssertNil(list.rename, key)
        }
        for id in ["edit.cut", "edit.paste", "file.trash", "file.info"] {
            XCTAssertFalse(controller.commands.run(id), id)
        }
        list.startRename()
        XCTAssertNil(list.rename)
        // Nor can anything be put into it from the other pane.
        try make("right/new.txt")
        controller.activate(1)
        try await until("the new file is seen") { list.setCursor("new.txt") }
        controller.bar.say("nothing yet")
        press("f5")
        XCTAssertEqual(said, refusal)
        XCTAssertTrue(Archives.isFull(trip) && Archives.isFull(joined(trip, "days")))
        XCTAssertFalse(Archives.isFull(right))
        XCTAssertFalse(controller.panes[0].table.canTake)
    }

    func testTheClipboardCopiesOutOfIt() async throws {
        try await makeTrip()
        try await goInside()
        list.setCursor("notes.txt")
        controller.commands.run("edit.copy")
        XCTAssertEqual(Clipboard.paths, [joined(trip, "notes.txt")])
        XCTAssertTrue(Clipboard.hasFiles && Clipboard.hasPacked && !Clipboard.isCut)
        controller.activate(1)
        controller.commands.run("edit.moveHere")
        try await arrives("right/notes.txt", "pack the tent")
    }

    func testAnotherProgramGetsRealFiles() async throws {
        try await makeTrip()
        try await goInside()
        press("cmd+a")
        controller.commands.run("edit.copy")
        let taken = joined(store.folder, "taken-out")
        XCTAssertTrue((try? FileManager.default.subpathsOfDirectory(atPath: taken))?.contains { $0.hasSuffix("first.txt") } != true)
        // This is what the other program does when somebody pastes there.
        let urls =
            NSPasteboard.general.readObjects(
                forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true]) as? [URL] ?? []
        XCTAssertEqual(urls.map(Paths.of).map(nameOf), ["days", "notes.txt"])
        XCTAssertEqual(try? String(contentsOf: urls[0].appending(path: "first.txt"), encoding: .utf8), "rain")
        XCTAssertEqual(try? String(contentsOf: urls[1], encoding: .utf8), "pack the tent")
        Clipboard.clear()
    }

    func testAFileCanBeDraggedOut() async throws {
        try await makeTrip()
        try await goInside()
        let row = try XCTUnwrap(list.row(of: "notes.txt"))
        let promise = try XCTUnwrap(list.dragged(row: row) as? PackedPromise)
        // This program sees where it is.
        let board = NSPasteboard.withUniqueName()
        defer { board.releaseGlobally() }
        board.writeObjects([promise])
        XCTAssertEqual(FilesOutside.paths(on: board), [joined(trip, "notes.txt")])
        // Another one says where it wants it.
        let place = URL(fileURLWithPath: joined(right, "dragged.txt"))
        let problem: (any Error)? = await withCheckedContinuation { continuation in
            promise.delegate?.filePromiseProvider(promise, writePromiseTo: place) {
                continuation.resume(returning: $0)
            }
        }
        XCTAssertNil(problem)
        XCTAssertEqual(text("right/dragged.txt"), "pack the tent")
    }

    func testAnotherProgramGetsNothingWithoutThePassword() async throws {
        try await makeTrip(password: "secret")
        let paths = [joined(trip, "notes.txt")]
        XCTAssertThrowsError(try Archives.giveOut(paths, atMost: .max)) { error in
            XCTAssertEqual((error as? Archives.Failure)?.isLocked, true)
            FilesOutside.say(error)
        }
        try await until("the person hears why") { said?.contains("password") == true }
        let answer = await Archives.unlock(trip, with: "secret")
        XCTAssertNil(answer)
        try Archives.giveOut(paths, atMost: .max)
        let place = try XCTUnwrap(Archives.placesOutside(paths).first)
        XCTAssertEqual(try? String(contentsOfFile: place, encoding: .utf8), "pack the tent")
    }

    func testAProgramGetsACopy() async throws {
        try await makeTrip()
        try await goInside()
        var given: [String] = []
        let path = joined(trip, "days/first.txt")
        controller.withFiles([path, joined(left, "one.txt")]) { given = $0 }
        try await until("the files are there") { given.count == 2 }
        XCTAssertNotEqual(given[0], path)
        XCTAssertEqual(try? String(contentsOfFile: given[0], encoding: .utf8), "rain")
        XCTAssertEqual(given[1], joined(left, "one.txt"))
    }

    // MARK: Searching

    func testASearchInsideLooksThere() async throws {
        try await makeTrip()
        try await goInside()
        controller.active.startSearch(contents: false, name: "first")
        try await until("the file is found") {
            controller.active.showsFound && list.listing?.count == 1 && !controller.active.isReading
        }
        XCTAssertTrue(list.setCursor("days/first.txt"))
        // It is still an archive.
        XCTAssertTrue(list.isChoicePacked)
        controller.active.takeKeys()
        press("f8")
        XCTAssertEqual(said, "Files inside an archive cannot be changed")
        press("f5")
        try await arrives("right/first.txt", "rain")
    }

    func testASearchLooksIntoArchivesToo() async throws {
        try await makeTrip()
        try make("left/notes.md", "on the disk")
        var query = SearchQuery()
        query.name = "notes"
        controller.active.openSearch(query)
        try await until("one is found") { controller.active.showsFound && list.listing?.count == 1 }
        query.withArchives = true
        controller.active.openSearch(query)
        try await until("both are found") { list.listing?.count == 2 }
        let listing = try XCTUnwrap(list.listing)
        let packed = try XCTUnwrap(listing.find("trip.zip/notes.txt"))
        XCTAssertTrue(listing.isPacked(packed) && listing.isQuick(packed))
        XCTAssertFalse(listing.isPacked(try XCTUnwrap(listing.find("notes.md"))))
        // Only what is in the archive cannot be changed.
        list.setCursor("trip.zip/notes.txt")
        XCTAssertFalse(controller.commands["file.trash"].map(controller.commands.isPossible) ?? true)
        list.setCursor("notes.md")
        XCTAssertTrue(controller.commands["file.trash"].map(controller.commands.isPossible) ?? false)
        // Both at once can be copied, but not moved.
        list.changeMarks { $0.markAll(.all) }
        XCTAssertFalse(controller.commands.run("file.move"))
        controller.commands.run("file.copy")
        try await arrives("right/notes.txt", "pack the tent")
        XCTAssertEqual(text("right/notes.md"), "on the disk")
    }

    // MARK: Extracting and making

    func testExtractingMakesAFolderAndCanBeUndone() async throws {
        try await makeTrip()
        press("opt+shift+f9")
        try await arrives("left/trip/notes.txt", "pack the tent")
        XCTAssertEqual(text("left/trip/days/first.txt"), "rain")
        controller.commands.run("edit.undo")
        try await until("it is gone") { !exists("left/trip") }
        try await quiet()
        list.setCursor("trip.zip")
        store.settings.askBeforeCopy = true
        press("opt+f9")
        try await until("the plan is shown") { controller.sheet?.plan?.state == .ready }
        XCTAssertEqual(controller.sheet?.title, "Extract “trip.zip”")
        XCTAssertEqual(controller.sheet?.hasName, false)
        controller.sheet?.go()
        try await arrives("right/trip/days/second.txt", "sun")
    }

    func testOnlyArchivesCanBeExtracted() async throws {
        try await makeTrip()
        let extract = try XCTUnwrap(controller.commands["archive.extract"])
        XCTAssertTrue(controller.commands.isPossible(extract))
        list.setCursor("one.txt")
        XCTAssertFalse(controller.commands.isPossible(extract))
        press("cmd+a")
        XCTAssertFalse(controller.commands.isPossible(extract))
    }

    func testANewArchiveIsMade() async throws {
        list.setCursor("one.txt")
        press("opt+f5")
        let model = try XCTUnwrap(controller.packSheet)
        XCTAssertEqual(model.name, "one")
        XCTAssertEqual(model.folder, left)
        // Whoever types the ending, too, does not get it twice.
        model.name = "both.zip"
        XCTAssertEqual(model.fileName, "both.zip")
        model.format = .tarZst
        XCTAssertEqual(model.fileName, "both.zip.tar.zst")
        model.format = .zip
        model.go()
        try await until("the archive is there") { exists("left/both.zip") }
        try await quiet()
        // The new archive is what the person wants to see.
        try await until("the cursor is on it") { cursor == "both.zip" }
        XCTAssertNil(window.attachedSheet)
        press("return")
        try await shows(["one.txt"])
    }

    func testANewArchiveCanHaveAPasswordAndReplaceAnOldOne() async throws {
        try make("right/a.zip", "old")
        list.setCursor("one.txt")
        press("opt+f5")
        let model = try XCTUnwrap(controller.packSheet)
        model.name = "a"
        XCTAssertFalse(model.isTaken)
        model.destination = right
        XCTAssertTrue(model.isTaken)
        (model.replaces, model.password) = (true, "secret")
        model.go()
        try await until("the old one is replaced") { text("right/a.zip") != "old" }
        try await quiet()
        // The next one goes to the other pane too.
        XCTAssertTrue(store.settings.packToOther)
        XCTAssertThrowsError(try Archives.takeOut(joined(right, "a.zip/one.txt"), atMost: .max)) { error in
            XCTAssertEqual((error as? Archives.Failure)?.isLocked, true)
        }
    }

    // MARK: Without a window

    func testNamesOfArchives() {
        for name in ["a.zip", "a.tar.gz", "a.7z", "A.ZIP"] { XCTAssertTrue(Archives.isName(name), name) }
        for name in ["a.txt", "a.docx", "zip"] { XCTAssertFalse(Archives.isName(name), name) }
        XCTAssertTrue(Archives.mayBeArchive("a.docx"))
        XCTAssertEqual(Archives.named(in: "/x/a.zip/b/c.txt"), "/x/a.zip")
        XCTAssertNil(Archives.named(in: "/x/a.zip"))
        XCTAssertTrue(Archives.contains("/x/a.zip", "/x/a.zip/b"))
        XCTAssertFalse(Archives.contains("", "/x"))
    }

    func testCopiesOfAProgramThatHasGoneAreRemoved() async throws {
        let copies = joined(root, "copies")
        try make(folder: "copies/1234567/old")
        Archives.keepCopies(in: copies)
        try await until("the old ones are gone") { !exists("copies/1234567") }
        try await makeTrip()
        let copy = try Archives.takeOut(joined(trip, "notes.txt"), atMost: .max)
        XCTAssertTrue(copy.hasPrefix(copies))
        XCTAssertThrowsError(try Archives.takeOut(joined(trip, "days/first.txt"), atMost: 2)) { error in
            XCTAssertEqual((error as? Archives.Failure)?.isTooLarge, true)
        }
        Archives.removeCopies()
        XCTAssertFalse(FileManager.default.fileExists(atPath: copy))
    }
}
