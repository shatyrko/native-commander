import AppKit
import CryptoKit
import XCTest

@testable import NativeCommander

/// Checksums, and new files that are made out of others.
@MainActor
final class ConversionTests: WindowTestCase {
    private func sha(_ text: String) -> String {
        SHA256.hash(data: Data(text.utf8)).map { String(format: "%02x", $0) }.joined()
    }

    private func md5(_ text: String) -> String {
        Insecure.MD5.hash(data: Data(text.utf8)).map { String(format: "%02x", $0) }.joined()
    }

    /// Selects these files as soon as they are in the list.
    private func choose(_ names: [String]) async throws {
        for name in names { try await until("\(name) is in the list") { list.listing?.find(name) != nil } }
        list.changeMarks { listing in
            listing.markAll(.none)
            names.compactMap(listing.find).forEach { listing.mark($0, true) }
        }
    }

    private func checksums(_ names: String...) async throws -> ChecksumsModel {
        try await choose(names)
        XCTAssertTrue(controller.commands.run("file.checksums"))
        try await until("the sheet comes") { controller.sheetModel is ChecksumsModel }
        let model = try XCTUnwrap(controller.sheetModel as? ChecksumsModel)
        try await until("everything is counted") { model.isDone }
        return model
    }

    private func closed() async throws {
        press("escape")
        try await until("the sheet goes") { controller.sheetModel == nil && window.attachedSheet == nil }
    }

    func testAFileIsComparedWithACopiedSum() async throws {
        try make("left/a.iso", "hello")
        Clipboard.put(text: "SHA256: " + sha("hello").uppercased())
        let model = try await checksums("a.iso")
        // It was copied before, so nobody has to paste it.
        XCTAssertEqual(model.typed, sha("hello"))
        XCTAssertEqual(model.verdict.text, "SHA-256 is the same: this is exactly that file.")
        XCTAssertEqual(model.isSame, .sha256)
        XCTAssertEqual(model.counted[0]?.sums.count, 4)
        model.typed = sha("hellO")
        XCTAssertEqual(
            model.verdict.text, "SHA-256 is different: this is another file, or it is damaged.")
        XCTAssertNil(model.isSame)
        model.typed = md5("hello")
        XCTAssertTrue(model.verdict.text.hasPrefix("MD5 is the same: the file is complete."))
        model.typed = "hello"
        XCTAssertEqual(model.verdict.text, "This is no MD5, SHA-1, SHA-256 or SHA-512.")
        model.typed = ""
        XCTAssertEqual(model.verdict.text, "")
        model.copy(.md5)
        XCTAssertEqual(NSPasteboard.general.string(forType: .string), md5("hello"))
        Clipboard.put(text: "something else")
        try await closed()
        let again = try await checksums("a.iso")
        XCTAssertEqual(again.typed, "")
    }

    func testAListInTheFolderIsAsked() async throws {
        Clipboard.put(text: "nothing")
        try make("left/a.iso", "hello")
        try make("left/b.iso", "hello")
        try make("left/SHA256SUMS", sha("hello") + "  a.iso\n" + sha("other") + " *b.iso\n")
        let good = try await checksums("a.iso")
        XCTAssertEqual(good.verdict.text, "It is what “SHA256SUMS” in this folder says.")
        try await closed()
        let bad = try await checksums("b.iso")
        XCTAssertTrue(bad.verdict.text.hasPrefix("“SHA256SUMS” in this folder says something else"))
    }

    func testSeveralFilesAreCompared() async throws {
        for (name, text) in [("a", "hello"), ("b", "other"), ("c", "hello")] { try make("left/" + name, text) }
        let pair = try await checksums("a", "c")
        XCTAssertEqual(pair.verdict.text, "Both files are the same.")
        XCTAssertEqual(pair.lines.map(\.text)[1], "same as “a”")
        try await closed()
        let all = try await checksums("a", "b", "c")
        XCTAssertEqual(all.verdict.text, "Some files are the same: 2 of 3 are there more than once.")
        all.copyAll()
        let text = try XCTUnwrap(NSPasteboard.general.string(forType: .string))
        XCTAssertEqual(text, "\(sha("hello"))  a\n\(sha("other"))  b\n\(sha("hello"))  c\n")
        all.save()
        try await until("the list is written") { controller.bar.notice?.text == "“SHA256SUMS” is ready" }
        XCTAssertEqual(self.text("left/SHA256SUMS"), text)
        // It can be taken away again.
        controller.bar.notice?.undo?()
        try await quiet()
        XCTAssertFalse(exists("left/SHA256SUMS"))
    }

    func testAListIsChecked() async throws {
        try make("left/a", "hello")
        try make("left/Alpha/b", "hello")
        try make(
            "left/sums.md5",
            "# a remark\n\(md5("hello"))  a\n\(md5("else"))  ./Alpha/b\n\(md5("x"))  c\n")
        let list = try await checksums("sums.md5")
        XCTAssertEqual(
            list.lines.map { "\($0.name): \($0.text)" },
            ["a: right", "Alpha/b: different", "c: not there"])
        XCTAssertEqual(
            list.verdict.text,
            "One file is damaged, or it is another one. One file is not there. 1 of 3 are right.")
        try await closed()
        // A sum alone belongs to the file that is called like the list.
        try make("left/a.md5", md5("hello") + "\n")
        let alone = try await checksums("a.md5")
        XCTAssertEqual(alone.verdict.text, "The file is right.")
        try await closed()
        // What only looks like a list is a file like any other.
        try make("left/notes.md5", "nothing of that kind")
        let notes = try await checksums("notes.md5")
        XCTAssertEqual(notes.purpose, .one)
        notes.save()
        try await until("the sum is written") { exists("left/notes.md5.sha256") }
        XCTAssertEqual(text("left/notes.md5.sha256"), sha("nothing of that kind") + "  notes.md5\n")
    }

    func testANewFileNeverTouchesAnother() throws {
        let folder = joined(root, "right")
        let write = { NewFile.write(Data("new".utf8), in: folder, stem: "a", ending: ".txt") }
        try make("right/a.txt", "old")
        XCTAssertEqual(write().path, joined(folder, "a (2).txt"))
        XCTAssertEqual(write().path, joined(folder, "a (3).txt"))
        XCTAssertEqual(text("right/a.txt"), "old")
        XCTAssertEqual(NewFile.name(String(repeating: "ü", count: 200), ".jpg", 2).utf8.count, 254)
        XCTAssertFalse(NewFile.write(Data(), in: folder + "/nowhere", stem: "a", ending: "").problem.isEmpty)
    }

    func testWorkIsToldAboutAndCanBeStopped() async throws {
        let folder = right
        let steps = ["x", "y", "z"].map { name in
            FileWork.Step(source: joined(folder, name)) { goOn, tell in
                tell(1, 2)
                if name == "y" { return FileWork.Made(source: name, problem: "It is damaged.") }
                while name == "z", goOn.goesOn { usleep(1000) }
                guard goOn.goesOn else { return FileWork.Made(source: name) }
                let made = NewFile.write(Data(name.utf8), in: folder, stem: name, ending: ".new")
                return FileWork.Made(source: name, files: [made.path], problem: made.problem)
            }
        }
        let work = FileWork("Working", steps)
        controller.run(work)
        // The last one takes longer than anybody waits without a word.
        try await until("the sheet comes") { controller.sheetModel === work }
        XCTAssertEqual(work.now, "z")
        XCTAssertEqual(work.detail, "3 of 3 · Page 2 of 2")
        press("escape")
        try await until("it is over") { work.isOver && controller.works.isEmpty }
        XCTAssertEqual(work.made.map(\.files), [[joined(folder, "x.new")], [], []])
        try await until("what was made is told") { controller.bar.notice?.text == "“x.new” is ready" }
        // One of them did not work, and that is said.
        try await until("the problem is told") { window.attachedSheet != nil }
    }
}
