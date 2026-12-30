import AppKit
import XCTest

@testable import NativeCommander

@MainActor
final class FileTests: WindowTestCase {
    private func choose(_ names: String...) {
        list.changeMarks { listing in
            listing.markAll(.none)
            names.compactMap(listing.find).forEach { listing.mark($0, true) }
        }
    }

    private var sheet: CopyModel {
        get throws { try XCTUnwrap(controller.sheet) }
    }

    private func ready(_ model: CopyModel) async throws {
        try await until("the plan is ready") {
            controller.operations.look()
            model.look()
            return !model.isCounting
        }
    }

    func testCopyingStartsAtOnceWithoutTheQuestion() async throws {
        choose("one.txt", "Alpha")
        press("f5")
        try await quiet()
        XCTAssertNil(window.attachedSheet)
        XCTAssertEqual(text("right/Alpha/deep.txt"), "deep")
        XCTAssertTrue(exists("right/one.txt"))
        XCTAssertTrue(exists("left/one.txt"))
    }

    func testCopyingShowsAPlanAndTheSameKeyStartsIt() async throws {
        store.settings.askBeforeCopy = true
        choose("one.txt")
        press("f5")
        XCTAssertNotNil(window.attachedSheet)
        let model = try sheet
        try await ready(model)
        XCTAssertEqual(model.plan?.files, 1)
        XCTAssertFalse(exists("right/one.txt"))
        press("f5")
        try await quiet()
        XCTAssertNil(controller.sheet)
        XCTAssertTrue(exists("right/one.txt"))
    }

    func testThePlanCanGoElsewhereAndUnderAnotherName() async throws {
        store.settings.askBeforeCopy = true
        try make(folder: "new/place")
        choose("one.txt")
        press("f5")
        let model = try sheet
        model.destination = joined(root, "new/place")
        model.name = "other.txt"
        model.go()
        try await until("it has started") { controller.sheet == nil }
        try await quiet()
        XCTAssertTrue(exists("new/place/other.txt"))
    }

    func testMovingTakesTheSourceAwayAndUndoBringsItBack() async throws {
        choose("Alpha", "two.txt")
        press("f6")
        try await quiet()
        XCTAssertFalse(exists("left/Alpha"))
        XCTAssertTrue(exists("right/Alpha/deep.txt"))
        press("cmd+z")
        try await quiet()
        XCTAssertTrue(exists("left/Alpha/deep.txt"))
        XCTAssertFalse(exists("right/two.txt"))
        press("shift+cmd+z")
        try await quiet()
        XCTAssertTrue(exists("right/two.txt"))
    }

    func testTakenNamesAreAskedAboutBeforeTheStart() async throws {
        try make("right/one.txt", "another")
        choose("one.txt", "two.txt")
        press("f5")
        try await until("the question comes") {
            controller.operations.look()
            return controller.sheet != nil
        }
        let model = try sheet
        try await ready(model)
        XCTAssertFalse(exists("right/two.txt"))
        XCTAssertEqual(model.conflicts.map { nameOf($0.target) }, ["one.txt"])
        model.answerAll(.keepBoth)
        model.go()
        try await quiet()
        XCTAssertEqual(text("right/one.txt"), "another")
        XCTAssertTrue(exists("right/two.txt"))
        let kept = try FileManager.default.contentsOfDirectory(atPath: right)
        XCTAssertEqual(kept.count, 3, "\(kept)")
    }

    func testLeavingTheQuestionsStartsNothing() async throws {
        try make("right/one.txt", "another")
        choose("one.txt", "two.txt")
        press("f5")
        try await until("the question comes") {
            controller.operations.look()
            return controller.sheet != nil
        }
        try sheet.cancel()
        try await quiet()
        XCTAssertNil(controller.sheet)
        XCTAssertFalse(exists("right/two.txt"))
        XCTAssertEqual(text("right/one.txt"), "another")
    }

    func testInOnePaneThePlanIsAlwaysShown() async throws {
        controller.showOnePane(true)
        choose("one.txt")
        press("f5")
        XCTAssertNotNil(controller.sheet)
        try sheet.cancel()
    }

    func testTheClipboardCopiesAndMoves() async throws {
        choose("one.txt")
        press("cmd+c")
        press("tab")
        press("cmd+v")
        try await quiet()
        XCTAssertTrue(exists("right/one.txt"))
        XCTAssertTrue(exists("left/one.txt"))
        press("tab")
        choose("two.txt")
        press("cmd+x")
        XCTAssertTrue(Clipboard.isCut)
        press("tab")
        press("cmd+v")
        try await quiet()
        XCTAssertTrue(exists("right/two.txt"))
        XCTAssertFalse(exists("left/two.txt"))
        XCTAssertFalse(Clipboard.hasFiles)
    }

    func testCopiedFilesCanBeMovedInstead() async throws {
        choose("one.txt")
        press("cmd+c", "tab", "opt+cmd+v")
        try await quiet()
        XCTAssertTrue(exists("right/one.txt"))
        XCTAssertFalse(exists("left/one.txt"))
    }

    func testDroppedFilesGoIntoTheFolder() async throws {
        controller.dropped([joined(left, "one.txt")], on: joined(left, "beta"), moving: true)
        try await quiet()
        XCTAssertTrue(exists("left/beta/one.txt"))
        XCTAssertFalse(exists("left/one.txt"))
    }

    func testANameIsChangedInItsRow() async throws {
        XCTAssertTrue(list.setCursor("one.txt"))
        press("f2")
        let field = try XCTUnwrap(list.rename)
        field.stringValue = "zebra.txt"
        list.endRename(accept: true)
        try await quiet()
        XCTAssertTrue(exists("left/zebra.txt"))
        XCTAssertFalse(exists("left/one.txt"))
        try await until("the cursor is on the new name") { cursor == "zebra.txt" }
    }

    func testATakenNameIsRefusedInTheRow() async throws {
        XCTAssertTrue(list.setCursor("one.txt"))
        press("f2")
        try XCTUnwrap(list.rename).stringValue = "two.txt"
        list.endRename(accept: true)
        XCTAssertNotNil(list.rename)
        list.endRename(accept: false)
        XCTAssertTrue(exists("left/one.txt"))
        XCTAssertEqual(text("left/two.txt")?.count, 2000)
    }

    func testDeletingForGoodAlwaysAsks() async throws {
        choose("one.txt")
        press("opt+cmd+delete")
        XCTAssertNotNil(window.attachedSheet)
        XCTAssertTrue(exists("left/one.txt"))
        window.endSheet(window.attachedSheet!, returnCode: .alertFirstButtonReturn)
        try await until("the file is gone") { !exists("left/one.txt") }
    }

    func testTheTrashAsksOnlyIfWanted() async throws {
        store.settings.askBeforeTrash = true
        choose("one.txt")
        press("cmd+delete")
        XCTAssertNotNil(window.attachedSheet)
        window.endSheet(window.attachedSheet!, returnCode: .alertSecondButtonReturn)
        XCTAssertTrue(exists("left/one.txt"))
        XCTAssertTrue(controller.operations.jobs.isEmpty)
    }

    /// With the real trash of this Mac: the file leaves it again.
    func testUndoBringsBackFromTheTrash() async throws {
        choose("two.txt")
        press("cmd+delete")
        try await quiet()
        XCTAssertFalse(exists("left/two.txt"))
        press("cmd+z")
        try await quiet()
        XCTAssertEqual(text("left/two.txt")?.count, 2000)
    }

    func testWhatDidNotWorkStaysSelected() async throws {
        choose("one.txt", "two.txt")
        try FileManager.default.setAttributes(
            [.posixPermissions: 0], ofItemAtPath: joined(left, "two.txt"))
        press("f5")
        try await quiet()
        XCTAssertTrue(exists("right/one.txt"))
        XCTAssertEqual(marked(), ["two.txt"])
        XCTAssertTrue(controller.panesView.isBarShown)
    }

    func testKeysDoNothingWhileAQuestionIsOpen() {
        choose("one.txt")
        press("opt+cmd+delete")
        XCTAssertFalse(controller.commands.run("file.copy"))
        XCTAssertFalse(controller.commands.run("pane.swap"))
        window.endSheet(window.attachedSheet!, returnCode: .alertSecondButtonReturn)
        XCTAssertTrue(controller.commands.run("pane.swap"))
    }

    func testTagsAreThoseOfTheFinder() throws {
        let path = joined(left, "one.txt")
        try Tags.set(["Red", "Mine"], of: path)
        XCTAssertEqual(Tags.names(of: path), ["Red", "Mine"])
        let url = URL(fileURLWithPath: path)
        XCTAssertEqual(try url.resourceValues(forKeys: [.tagNamesKey]).tagNames, ["Red", "Mine"])
    }

    func testAFolderThatIsNotThereIsMade() async throws {
        store.settings.askBeforeCopy = true
        choose("one.txt")
        press("f5")
        let model = try sheet
        model.destination = joined(root, "far/away")
        model.go()
        try await until("it has started") { controller.sheet == nil }
        try await quiet()
        XCTAssertTrue(exists("far/away/one.txt"))
        // Undo takes the folders away again.
        press("cmd+z")
        try await quiet()
        XCTAssertFalse(exists("far"))
    }

    func testNamesCanBeLeftOut() async throws {
        store.settings.askBeforeCopy = true
        try make("left/Alpha/inside/a.tmp")
        try make(folder: "left/Alpha/node_modules")
        try make("left/Alpha/node_modules/b.txt")
        choose("Alpha")
        press("f5")
        let model = try sheet
        try await ready(model)
        XCTAssertTrue(model.canLeaveOut && model.canCheck)
        XCTAssertEqual(model.plan?.leftOut, 0)
        model.isLeavingOut = true
        try await ready(model)
        XCTAssertEqual(model.plan?.leftOut, 2)
        model.leftOut = "*.tmp"
        model.go()
        try await until("it has started") { controller.sheet == nil }
        try await quiet()
        XCTAssertTrue(exists("right/Alpha/deep.txt") && exists("right/Alpha/node_modules/b.txt"))
        XCTAssertTrue(exists("right/Alpha/inside"))
        XCTAssertFalse(exists("right/Alpha/inside/a.tmp"))
        XCTAssertEqual(store.settings.leaveOut, "*.tmp")
        // The next copy begins with everything again.
        choose("Alpha")
        press("shift+f5")
        XCTAssertFalse(try sheet.isLeavingOut)
        XCTAssertEqual(try sheet.leftOut, "*.tmp")
        try sheet.cancel()
    }

    func testCopiesAreCheckedWhenAPersonWantsIt() async throws {
        store.settings.checkCopies = .always
        // So that the disk cannot just share the blocks, which leaves nothing to check.
        try make("left/large.bin", String(repeating: "0123456789", count: 200_000))
        store.settings.askBeforeCopy = true
        try await until("it is in the list") { names().contains("large.bin") }
        choose("large.bin")
        press("f5")
        let model = try sheet
        try await ready(model)
        XCTAssertTrue(model.isChecked)
        XCTAssertEqual(model.manner.check, .always)
        model.isChecked = false
        XCTAssertEqual(model.manner.check, .never)
        model.isChecked = true
        model.go()
        try await quiet()
        XCTAssertEqual(text("right/large.bin")?.count, 2_000_000)

        // A move is checked unless nobody ever wants it.
        let moving = CopyModel(controller.operations, .move, [joined(left, "one.txt")], to: right, Settings())
        XCTAssertEqual(moving.manner.check, .moves)
        moving.cancel()
    }

    func testATextBecomesAFile() async throws {
        Clipboard.put(text: "Hello")
        XCTAssertTrue(Clipboard.hasContents)
        press("cmd+v")
        try await until("it is there") { exists("left/Pasted text.txt") }
        try await quiet()
        XCTAssertEqual(text("left/Pasted text.txt"), "Hello")
        try await until("the cursor is on it") { cursor == "Pasted text.txt" }
        XCTAssertEqual(controller.bar.notice?.text.contains("Pasted text.txt"), true)
        // Once more, under another name.
        press("cmd+v")
        try await until("there are two") { names().count { $0.hasPrefix("Pasted text") } == 2 }
        try await quiet()
        controller.bar.notice?.undo?()
        try await quiet()
        try await until("it is gone") { names().count { $0.hasPrefix("Pasted text") } == 1 }
    }

    func testTheEndingComesFromTheText() {
        for (text, ending) in [
            ("just words", ".txt"), ("#!/usr/bin/env python3\n", ".py"), ("#!/bin/sh\nls", ".sh"),
            ("{\"a\": [1, 2]}", ".json"), ("{not json}", ".txt"), ("<!DOCTYPE html><p>", ".html"),
            ("<?xml version=\"1.0\"?><svg></svg>", ".svg"), ("<?xml version=\"1.0\"?><a/>", ".xml"),
        ] {
            XCTAssertEqual(Clipboard.ending(of: text), ending, text)
        }
    }

    func testAPictureBecomesAFileAndAPasswordDoesNot() async throws {
        let picture = NSImage(size: NSSize(width: 4, height: 3), flipped: false) { place in
            NSColor.red.setFill()
            place.fill()
            return true
        }
        let tiff = try XCTUnwrap(picture.tiffRepresentation)
        let board = NSPasteboard.general
        board.clearContents()
        board.setData(tiff, forType: .tiff)
        press("cmd+v")
        try await until("it is there") { exists("left/Pasted picture.png") }
        try await quiet()
        XCTAssertNotNil(NSImage(contentsOfFile: joined(left, "Pasted picture.png")))

        board.clearContents()
        board.setString("secret", forType: .string)
        board.setString("", forType: .init("org.nspasteboard.ConcealedType"))
        XCTAssertEqual(Clipboard.contents()?.isSecret, true)
        press("cmd+v")
        try await quiet()
        XCTAssertFalse(exists("left/Pasted text.txt"))
        board.clearContents()
        XCTAssertNil(Clipboard.contents())
    }

    func testTheSpeedIsACurve() throws {
        let size = CGSize(width: 50, height: 40)
        XCTAssertEqual(SpeedCurve.points([], in: size, whole: 100), [])
        XCTAssertEqual(SpeedCurve.points([0, 0], in: size, whole: 100), [])
        let points = SpeedCurve.points([10, 0, 20, 5], in: size, whole: 99)
        XCTAssertEqual(points.map(\.x), [0, 0, 2, 3, 50])
        // The fastest is the highest, and the end goes on as it was.
        XCTAssertEqual(points.min { $0.y < $1.y }?.x, 2)
        XCTAssertEqual(points[3].y, points[4].y)
    }
}
