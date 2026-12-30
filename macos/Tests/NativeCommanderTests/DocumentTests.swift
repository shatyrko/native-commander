import AppKit
import CNativeCommander
import XCTest

@testable import NativeCommander

/// Documents of other programs that are read as texts.
@MainActor
final class DocumentTests: WindowTestCase {
    private let html = "<h1>Harbour</h1><p>Some <b>bold</b> words.</p><script>alert(1)</script>"

    private func choose(_ names: String...) async throws {
        for name in names { try await until("\(name) is in the list") { list.listing?.find(name) != nil } }
        list.changeMarks { listing in
            listing.markAll(.none)
            names.compactMap(listing.find).forEach { listing.mark($0, true) }
        }
    }

    /// A PDF file with one page for each of the drawings.
    private func pdf(_ path: String, _ pages: [(CGContext) -> Void]) throws {
        var box = CGRect(x: 0, y: 0, width: 595, height: 842)
        let file = try XCTUnwrap(
            CGContext(URL(fileURLWithPath: joined(root, path)) as CFURL, mediaBox: &box, nil))
        for draw in pages {
            file.beginPDFPage(nil)
            NSGraphicsContext.saveGraphicsState()
            NSGraphicsContext.current = NSGraphicsContext(cgContext: file, flipped: false)
            draw(file)
            NSGraphicsContext.restoreGraphicsState()
            file.endPDFPage()
        }
        file.closePDF()
    }

    private func write(_ text: String, _ x: CGFloat, _ y: CGFloat, _ size: CGFloat = 12, bold: Bool = false) {
        let font = NSFont(name: bold ? "Helvetica-Bold" : "Helvetica", size: size) ?? .systemFont(ofSize: size)
        NSAttributedString(string: text, attributes: [.font: font, .foregroundColor: NSColor.black])
            .draw(at: CGPoint(x: x, y: y))
    }

    /// A picture of letters, as from a camera.
    private func scan() throws -> CGImage {
        let context = try XCTUnwrap(
            CGContext(
                data: nil, width: 1200, height: 500, bitsPerComponent: 8, bytesPerRow: 0,
                space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue))
        context.setFillColor(.white)
        context.fill(CGRect(x: 0, y: 0, width: 1200, height: 500))
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = NSGraphicsContext(cgContext: context, flipped: false)
        write("The harbour is open today", 80, 300, 60)
        write("and closed tomorrow", 80, 200, 60)
        NSGraphicsContext.restoreGraphicsState()
        return try XCTUnwrap(context.makeImage())
    }

    func testADocumentBecomesAMarkdownFile() async throws {
        try make("left/page.html", html)
        try await choose("page.html")
        XCTAssertTrue(controller.commands.run("file.toMarkdown"))
        try await until("it is ready") { controller.bar.notice?.text == "“page.md” is ready" }
        XCTAssertEqual(text("left/page.md"), "# Harbour\n\nSome **bold** words.\n")
        try await until("the cursor is on it") { cursor == "page.md" }
        // Nothing is ever replaced.
        try await choose("page.html")
        controller.commands.run("file.toMarkdown")
        try await until("the second is ready") { controller.bar.notice?.text == "“page (2).md” is ready" }
        controller.bar.notice?.undo?()
        try await until("it is taken back") { !exists("left/page (2).md") }
        XCTAssertTrue(exists("left/page.md"))
        // Programs and folders are no documents.
        try make("left/tool.xyz", "x")
        try await choose("tool.xyz")
        XCTAssertFalse(controller.commands["file.toMarkdown"]?.isPossible() ?? true)
    }

    func testWhatCannotBeReadIsTold() async throws {
        try make("left/broken.docx", "PK no document")
        try make("left/boats.csv", "Boat,Length\nSeagull,12\n")
        try await choose("broken.docx", "boats.csv")
        controller.commands.run("file.toMarkdown")
        try await until("the problem is told") { window.attachedSheet != nil }
        // The other one is there all the same.
        try await until("the table is there") { exists("left/boats.md") }
        XCTAssertEqual(text("left/boats.md"), "| Boat | Length |\n| --- | --- |\n| Seagull | 12 |\n")
        XCTAssertFalse(exists("left/broken.md"))
        XCTAssertThrowsError(try Documents.read(joined(root, "left/broken.docx"))) {
            XCTAssertEqual(
                ($0 as? Documents.Failure)?.text,
                "It is damaged, or it is something else than its name says.")
        }
    }

    func testTheTextOfAFileIsCopied() async throws {
        try make("left/a.txt", "one\r\ntwo\r\n")
        try make("left/page.html", html)
        try await choose("a.txt", "page.html")
        XCTAssertTrue(controller.commands.run("edit.copyContents"))
        try await until("it is copied") {
            NSPasteboard.general.string(forType: .string)?.hasPrefix("one\ntwo\n") == true
        }
        XCTAssertTrue(NSPasteboard.general.string(forType: .string)?.contains("# Harbour") == true)
        XCTAssertEqual(controller.bar.notice?.text.hasPrefix("Copied a text of "), true)
    }

    func testAPrintedPageIsPutTogetherAgain() throws {
        try pdf(
            "left/print.pdf",
            [
                { _ in
                    self.write("The Harbour", 72, 760, 24, bold: true)
                    self.write("Every ship that comes here has to say who it is, and where it", 72, 720)
                    self.write("comes from. That is an old rule.", 72, 705)
                    for (row, cells) in [("Boat", "Length"), ("Seagull", "12"), ("Albatross", "30")].enumerated()
                    {
                        self.write(cells.0, 72, 650 - CGFloat(row) * 18)
                        self.write(cells.1, 300, 650 - CGFloat(row) * 18)
                    }
                }
            ])
        let text = try Documents.read(joined(root, "left/print.pdf")).markdown
        XCTAssertEqual(
            text,
            """
            # The Harbour

            Every ship that comes here has to say who it is, and where it comes from. That is an old rule.

            | Boat | Length |
            | --- | --- |
            | Seagull | 12 |
            | Albatross | 30 |

            """)
    }

    func testLettersInAScanAreRecognized() throws {
        let picture = try scan()
        try pdf(
            "left/scan.pdf",
            [
                { _ in self.write("Printed letters", 72, 700) },
                { $0.draw(picture, in: CGRect(x: 40, y: 500, width: 500, height: 208)) },
            ])
        let data = try XCTUnwrap(NSBitmapImageRep(cgImage: picture).representation(using: .png, properties: [:]))
        try data.write(to: URL(fileURLWithPath: joined(root, "left/scan.png")))
        for name in ["scan.pdf", "scan.png"] {
            let text = try Documents.read(joined(root, "left/" + name)).markdown
                .replacingOccurrences(of: "\n", with: " ")
            XCTAssertTrue(text.contains("The harbour is open today and closed tomorrow"), "\(name): \(text)")
            XCTAssertEqual(text.contains("Printed letters"), name == "scan.pdf")
        }
        // For a look nobody waits so long.
        XCTAssertFalse(
            try Documents.read(joined(root, "left/scan.pdf"), whole: false).markdown.contains("harbour"))
        try make("left/empty.png", "no picture")
        XCTAssertThrowsError(try Documents.read(joined(root, "left/empty.png")))
    }

    func testFilesGoToObsidian() async throws {
        // The command is there only for people who have Obsidian.
        try make("left/notes.txt", "one\n")
        try make("left/page.html", html)
        try make("left/photo.png", "x")
        try await choose("notes.txt")
        XCTAssertTrue(controller.vaults.isEmpty)
        XCTAssertFalse(controller.commands["file.toObsidian"]?.isPossible() ?? true)

        try make(folder: "Work")
        try make(folder: "My Notes")
        let (work, mine) = (joined(root, "Work"), joined(root, "My Notes"))
        try make(
            "obsidian.json",
            "{\"vaults\":{\"a\":{\"path\":\"\(work)\",\"ts\":1},"
                + "\"b\":{\"path\":\"\(mine)\",\"ts\":2,\"open\":true}}}")
        MainWindowController.listOfVaults = joined(root, "obsidian.json")
        controller.lookForVaults()
        try await until("they are found") { controller.vaults == [mine, work] }
        var opened: [String] = []
        controller.openAddress = { opened.append($0.absoluteString) }
        try await choose("notes.txt", "page.html", "photo.png")
        XCTAssertTrue(controller.commands.run("file.toObsidian"))
        let model = try XCTUnwrap(controller.sheetModel as? ObsidianModel)
        XCTAssertEqual(model.about, "2 files become notes. 1 item is copied as it is.")
        XCTAssertEqual(model.vault, mine)
        model.folder = "/In/../box "
        model.send()
        try await until("the notes are there") { controller.bar.notice?.text == "2 notes are in Obsidian" }
        try await until("the picture is there") { exists("My Notes/In/box/photo.png") }
        XCTAssertEqual(text("My Notes/In/box/notes.md"), "one\n")
        XCTAssertTrue(exists("My Notes/In/box/page.md"))
        let place = joined(mine, "In/box/notes.md")
        XCTAssertEqual(opened.count, 1)
        XCTAssertEqual(opened.first?.removingPercentEncoding, "obsidian://open?path=" + place)
        XCTAssertFalse(opened.first?.contains(" ") ?? true)
        XCTAssertEqual(store.settings.vaultFolder, "In/box")
        try await quiet()
    }
}
