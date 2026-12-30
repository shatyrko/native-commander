import AppKit
import PDFKit
import XCTest

@testable import NativeCommander

/// Pages of PDF files that become new files, and smaller ones.
@MainActor
final class PdfTests: WindowTestCase {
    /// Empty pages of these widths, all 200 high.
    private func book(_ path: String, _ widths: [Int]) throws {
        var objects = ["<</Type/Catalog/Pages 2 0 R>>", ""]
        var kids = ""
        for width in widths {
            kids += "\(objects.count + 1) 0 R "
            objects.append("<</Type/Page/Parent 2 0 R/MediaBox[0 0 \(width) 200]>>")
        }
        objects[1] = "<</Type/Pages/Count \(widths.count)/Kids[\(kids)]>>"
        var file = "%PDF-1.4\n"
        var places = "xref\n0 \(objects.count + 1)\n0000000000 65535 f \n"
        for (index, object) in objects.enumerated() {
            places += String(format: "%010d 00000 n \n", file.utf8.count)
            file += "\(index + 1) 0 obj\n\(object)\nendobj\n"
        }
        let start = file.utf8.count
        try make(
            path,
            file + places + "trailer\n<</Root 1 0 R/Size \(objects.count + 1)>>\nstartxref\n\(start)\n%%EOF\n")
    }

    /// How wide the pages are; one that lies on its side is 200 wide.
    private func widths(_ path: String) -> [Int] {
        guard let file = PDFDocument(url: URL(fileURLWithPath: joined(root, path))) else { return [] }
        return (0..<file.pageCount).compactMap { file.page(at: $0).map { Int($0.shownSize.width.rounded()) } }
    }

    private func choose(_ names: [String]) async throws {
        for name in names { try await until("\(name) is in the list") { list.listing?.find(name) != nil } }
        list.changeMarks { listing in
            listing.markAll(.none)
            names.compactMap(listing.find).forEach { listing.mark($0, true) }
        }
    }

    private func pages(_ names: String...) async throws -> PdfModel {
        try await choose(names)
        XCTAssertTrue(controller.commands.run("file.pdfPages"))
        try await until("the pages come") { controller.sheetModel is PdfModel }
        return try XCTUnwrap(controller.sheetModel as? PdfModel)
    }

    func testPagesAreWrittenAsAText() {
        let read = { (text: String) in PdfFile.pages(in: text, of: 12).map(PdfFile.text) ?? "nothing" }
        XCTAssertEqual(read("1-3, 7"), "1-3, 7")
        XCTAssertEqual(read("1,2,3"), "1-3")
        XCTAssertEqual(read(" 2 4;6 – 8 "), "2, 4, 6-8")
        XCTAssertEqual(read("10-"), "10-12")
        XCTAssertEqual(read("-2"), "1-2")
        XCTAssertEqual(read("5-3"), "5-3")
        XCTAssertEqual(read("2, 1"), "2, 1")
        XCTAssertEqual(read("3, 1-4"), "3, 1-2, 4")
        XCTAssertEqual(read(""), "")
        for wrong in ["0", "13", "1-13", "a", "-", "1--3", "1.5", "99999999999999999999"] {
            XCTAssertEqual(read(wrong), "nothing", wrong)
        }
    }

    func testPagesAreMovedTurnedAndLeftOut() async throws {
        try book("left/a.pdf", [100, 110, 120, 130, 140])
        let model = try await pages("a.pdf")
        let numbers = { model.pages.pages.map { $0.number + 1 } }
        XCTAssertEqual(model.numbers, "1-5")
        XCTAssertTrue(model.summary.contains("All 5 pages"))
        try await until("the names are known") { model.summary.contains("“a (2).pdf”") }
        model.pages.choose([1, 2])
        model.pages.turn(1)
        XCTAssertTrue(model.summary.contains("2 turned"))
        model.pages.move(1)
        XCTAssertEqual(numbers(), [1, 4, 2, 3, 5])
        model.pages.move(-1)
        model.pages.move(-1)
        XCTAssertEqual(numbers(), [2, 3, 1, 4, 5])
        XCTAssertEqual(model.pages.chosen, [0, 1])
        model.pages.choose([4])
        model.pages.switchIn()
        XCTAssertEqual(model.numbers, "2-3, 1, 4")
        model.pages.switchIn()
        XCTAssertEqual(model.numbers, "2-3, 1, 4-5")
        model.pages.undo()
        XCTAssertTrue(model.summary.contains("4 of 5 pages"))
        model.name = "new"
        press("return")
        try await until("the new file is ready") { controller.bar.notice?.text == "“new.pdf” is ready" }
        XCTAssertEqual(widths("left/new.pdf"), [200, 200, 100, 130])
        XCTAssertEqual(widths("left/a.pdf"), [100, 110, 120, 130, 140])
    }

    func testTheTextAndThePicturesAreTheSame() async throws {
        try book("left/a.pdf", [100, 110, 120, 130, 140])
        let model = try await pages("a.pdf")
        model.write("2-3,5")
        XCTAssertEqual(model.pages.pages.map(\.number), [0, 1, 2, 3, 4])
        XCTAssertEqual(model.pages.numbersIn, [1, 2, 4])
        // While somebody writes, the text stays as it is.
        XCTAssertEqual(model.numbers, "2-3,5")
        model.write("5,2-3")
        XCTAssertEqual(model.pages.pages.map(\.number), [4, 1, 2, 0, 3])
        model.write("5,2-3,9")
        XCTAssertTrue(model.summary.contains("only the pages 1 to 5"))
        XCTAssertFalse(model.isPossible)
        model.write("5,2-3")
        model.finishTyping()
        XCTAssertEqual(model.numbers, "5, 2-3")
        model.make()
        try await until("the new file is ready") { controller.bar.notice?.text == "“a (2).pdf” is ready" }
        XCTAssertEqual(widths("left/a (2).pdf"), [140, 110, 120])
    }

    func testThePicturesAreAGridThatCanBeUsed() async throws {
        try book("left/a.pdf", [100, 110, 120])
        let model = try await pages("a.pdf")
        let grid = PagesGrid(model.pages)
        grid.scrollView.frame = NSRect(x: 0, y: 0, width: 700, height: 300)
        grid.show(model.pages.pages, model.pages.chosen, model.pages.side)
        grid.scrollView.layoutSubtreeIfNeeded()
        XCTAssertEqual(grid.view.numberOfItems(inSection: 0), 3)
        XCTAssertEqual(grid.view.selectionIndexPaths, [IndexPath(item: 0, section: 0)])
        // One that is dragged behind the last one.
        model.pages.place(before: 3)
        XCTAssertEqual(model.pages.pages.map(\.number), [1, 2, 0])
        XCTAssertEqual(model.pages.chosen, [2])
        let drawn = await model.pages.painter.draw(0, 1, side: 200)
        XCTAssertEqual(drawn.map { [$0.image.width, $0.image.height] }, [110, 200])
    }

    func testSeveralFilesBecomeOne() async throws {
        try book("left/a.pdf", [100, 110])
        try book("left/b.pdf", [120])
        try make("left/c.txt", "no pages")
        try await choose(["c.txt"])
        XCTAssertFalse(controller.commands["file.pdfPages"]?.isPossible() ?? true)
        let model = try await pages("a.pdf", "b.pdf")
        XCTAssertEqual(model.numbers, "1-3")
        model.make()
        try await until("it is ready") { controller.bar.notice?.text == "“Merged.pdf” is ready" }
        XCTAssertEqual(widths("left/Merged.pdf"), [100, 110, 120])
        try await until("the cursor is on it") { cursor == "Merged.pdf" }
        controller.bar.notice?.undo?()
        try await until("it is taken back") { !exists("left/Merged.pdf") }
        XCTAssertTrue(exists("left/a.pdf") && exists("left/b.pdf"))
    }

    func testOneFileBecomesSeveral() async throws {
        try book("left/a.pdf", (0..<11).map { 100 + $0 })
        let model = try await pages("a.pdf")
        model.parts = .some
        model.each = 4
        XCTAssertTrue(model.summary.contains("3 new files, from “a 1.pdf” to “a 3.pdf”"))
        model.parts = .each
        XCTAssertTrue(model.summary.contains("11 new files, from “a 01.pdf” to “a 11.pdf”"))
        model.parts = .some
        model.make()
        try await until("they are ready") { controller.bar.notice?.text == "3 files are ready" }
        XCTAssertEqual(widths("left/a 1.pdf"), [100, 101, 102, 103])
        XCTAssertEqual(widths("left/a 3.pdf"), [108, 109, 110])
    }

    func testALockedFileAsksForItsPassword() async throws {
        try book("left/plain.pdf", [100, 300])
        let plain = try XCTUnwrap(PDFDocument(url: URL(fileURLWithPath: joined(root, "left/plain.pdf"))))
        XCTAssertTrue(
            plain.write(
                toFile: joined(root, "left/locked.pdf"),
                withOptions: [.userPasswordOption: "open", .ownerPasswordOption: "own"]))
        try await choose(["locked.pdf"])
        controller.commands.run("file.pdfPages")
        try await until("the password is asked for") { controller.passwordSheet != nil }
        controller.passwordSheet?.password = "wrong"
        controller.passwordSheet?.check()
        try await until("it says no") { controller.passwordSheet?.problem == "The password is wrong." }
        controller.passwordSheet?.password = "open"
        controller.passwordSheet?.check()
        try await until("the pages come") { controller.sheetModel is PdfModel }
        let model = try XCTUnwrap(controller.sheetModel as? PdfModel)
        XCTAssertTrue(model.summary.contains("no password"))
        model.make()
        try await until("it is ready") { controller.bar.notice?.text == "“locked (2).pdf” is ready" }
        XCTAssertEqual(widths("left/locked (2).pdf"), [100, 300])
        // Who does not know it can leave.
        try await choose(["locked.pdf"])
        controller.commands.run("file.pdfPages")
        try await until("the password is asked for again") { controller.passwordSheet != nil }
        controller.passwordSheet?.end(.cancelled)
        try await until("everything is gone") { window.attachedSheet == nil }
    }

    func testDamagedFilesAreNamed() async throws {
        try book("left/a.pdf", [100])
        try make("left/b.pdf", "no pages at all")
        let model = try await pages("a.pdf", "b.pdf")
        XCTAssertEqual(model.problems, ["b.pdf: The file is damaged, or it is no PDF."])
        XCTAssertTrue(model.summary.contains("One page"))
        press("escape")
        try await until("the sheet goes") { controller.sheetModel == nil && window.attachedSheet == nil }
        try await choose(["b.pdf"])
        controller.commands.run("file.pdfPages")
        try await until("it is told") { window.attachedSheet != nil }
        XCTAssertNil(controller.sheetModel)
    }

    // MARK: Smaller ones

    /// A page with a picture of 1500 dots on each side, on which every dot has another color.
    private func photo(_ path: String) throws {
        let side = 1500
        var state: UInt64 = 88_172_645_463_325_252
        var dots = [UInt8](repeating: 255, count: side * side * 4)
        for index in 0..<side * side {
            state ^= state << 13
            state ^= state >> 7
            state ^= state << 17
            // Something like a photograph: slow changes and a little noise.
            let (x, y) = (index % side, index / side)
            dots[index * 4] = UInt8((x / 8 + Int(state & 15)) & 255)
            dots[index * 4 + 1] = UInt8((y / 8 + Int(state >> 8 & 15)) & 255)
            dots[index * 4 + 2] = UInt8(((x + y) / 16 + Int(state >> 16 & 15)) & 255)
        }
        let image = dots.withUnsafeMutableBytes { bytes in
            CGContext(
                data: bytes.baseAddress, width: side, height: side, bitsPerComponent: 8, bytesPerRow: side * 4,
                space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)?
                .makeImage()
        }
        var box = CGRect(x: 0, y: 0, width: 400, height: 500)
        let file = try XCTUnwrap(
            CGContext(URL(fileURLWithPath: joined(root, path)) as CFURL, mediaBox: &box, nil))
        file.beginPDFPage(nil)
        file.draw(try XCTUnwrap(image), in: CGRect(x: 50, y: 100, width: 300, height: 300))
        file.endPDFPage()
        file.closePDF()
    }

    private func size(_ path: String) throws -> Int {
        try XCTUnwrap(FileManager.default.attributesOfItem(atPath: joined(root, path))[.size] as? Int)
    }

    func testAPdfBecomesSmaller() async throws {
        try photo("left/photo.pdf")
        try await choose(["photo.pdf"])
        XCTAssertTrue(controller.commands.run("file.pdfShrink"))
        try await until("the sheet comes") { controller.sheetModel is ShrinkModel }
        let model = try XCTUnwrap(controller.sheetModel as? ShrinkModel)
        XCTAssertEqual(model.level, 1)
        try await until("all are tried") { model.tried.count == 3 }
        let sizes = (0..<3).compactMap { model.tried[$0]?.size }
        XCTAssertTrue(sizes[0] < sizes[1] && sizes[1] < sizes[2], "\(sizes)")
        XCTAssertTrue(sizes[1] < (try size("left/photo.pdf")))
        XCTAssertTrue(model.summary.contains("One picture loses some detail."), model.summary)
        XCTAssertNotNil(model.tried[1]?.pieces)
        XCTAssertEqual(model.name, "photo small")
        model.shrink()
        try await until("it is ready") { controller.bar.notice?.text == "“photo small.pdf” is ready" }
        XCTAssertEqual(try size("left/photo small.pdf"), sizes[1])
        XCTAssertEqual(widths("left/photo small.pdf"), [400])
    }

    func testAPdfWithoutPicturesStaysAsItIs() async throws {
        try book("left/a.pdf", [100])
        try await choose(["a.pdf"])
        controller.commands.run("file.pdfShrink")
        try await until("the sheet comes") { controller.sheetModel is ShrinkModel }
        let model = try XCTUnwrap(controller.sheetModel as? ShrinkModel)
        try await until("it is tried") { model.tried[1] != nil }
        XCTAssertFalse(model.isPossible)
        XCTAssertTrue(model.summary.contains("It cannot get smaller this way."))
    }
}
