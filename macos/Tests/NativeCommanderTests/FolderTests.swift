import AppKit
import XCTest

@testable import NativeCommander

/// What a folder says about itself, and how large the folders in a list are.
@MainActor
final class FolderTests: WindowTestCase {
    private func size(_ name: String) -> Int64? {
        list.listing.flatMap { listing in listing.find(name).flatMap { listing.entry($0)?.size } }
    }

    private func fill(_ path: String, _ size: Int) throws { try make(path, String(repeating: "x", count: size)) }

    // MARK: The page

    func testAFolderDescribesItself() async throws {
        try fill("left/Alpha/photos/sea.jpg", 80_000, in: "left/Alpha/photos")
        try fill("left/Alpha/inside/paper.pdf", 10_000)
        try make("left/Alpha/README.md", "# The Work\n\nIt is about **boats**.\n")
        list.setCursor("Alpha")
        controller.showPreview(true)
        let model = controller.preview
        try await until("it is counted") { model.digest?.isDone == true && model.brief?.readme != nil }
        let facts = try XCTUnwrap(model.digest?.facts)
        XCTAssertEqual(facts.files, 4)
        XCTAssertEqual(facts.folders, 2)
        XCTAssertEqual(facts.parts.first?.below, "photos")
        XCTAssertEqual(facts.parts.first?.isFolder, true)
        XCTAssertEqual(facts.largest.first?.below, "photos/sea.jpg")
        XCTAssertEqual(facts.classes[.pictures]?.bytes, 80_000)
        XCTAssertEqual(Set(FolderPage.kinds(facts)), [.pictures, .documents])
        let words = FolderPage.words(facts, model.brief)
        XCTAssertEqual(words.size, Texts.size(facts.bytes))
        XCTAssertEqual(words.what, "4 files in 2 folders")
        XCTAssertEqual(words.note, "")
        XCTAssertEqual(model.brief?.readme?.blocks.count, 2)

        // A click goes there.
        model.onWanted(joined(left, "Alpha/photos/sea.jpg"))
        try await until("it is there") {
            controller.active.folder == joined(left, "Alpha/photos") && list.cursorPath == "sea.jpg"
        }
    }

    func testAFolderWithLittleSaysSo() {
        var facts = FolderFacts()
        facts.isRunning = false
        XCTAssertEqual(FolderPage.words(facts, nil).what, "This folder is empty")
        facts.folders = 2
        XCTAssertEqual(FolderPage.words(facts, nil).what, "No files, only 2 folders")
        facts.unreadable = 1
        XCTAssertEqual(FolderPage.words(facts, nil).note, "1 could not be read")
        XCTAssertEqual(FolderPage.words(nil, FolderBrief(folders: 1, files: 3)).what, "1 folder and 3 files")
    }

    func testWhatWasKnownStaysUntilItIsCountedAgain() async throws {
        list.setCursor("Alpha")
        controller.showPreview(true)
        let model = controller.preview
        try await until("it is counted") { model.digest?.isDone == true }
        XCTAssertEqual(model.digest?.facts?.files, 1)
        try make("left/Alpha/new.txt")
        for _ in 0..<3 { controller.lookBeside() }
        var wasEmpty = false
        try await until("it is counted again") {
            wasEmpty = wasEmpty || model.digest?.facts == nil
            return model.digest?.facts?.files == 2
        }
        XCTAssertFalse(wasEmpty)
        XCTAssertEqual(model.digest?.isDone, true)
    }

    // MARK: The README

    func testTheTextOfAReadmeIsTakenApart() throws {
        let text = """
            # Boats

            Some *words*
            go on. ![far](https://example.org/a.png)

            <p align="center">web</p>

            1. one
            2. two
               - deep

            > said

            ```
            code
              more
            ```

            | a | b |
            |---|---|
            | 1 |   |

            ---
            """
        let blocks = Readme.blocks(of: text, in: root)
        func plain(_ text: AttributedString) -> String { String(text.characters) }
        guard blocks.count == 9 else { return XCTFail("\(blocks)") }
        guard case .heading(1, let title) = blocks[0], case .text(let words) = blocks[1],
            case .point(0, "1.", let one) = blocks[2], case .point(0, "2.", _) = blocks[3],
            case .point(1, "•", let deep) = blocks[4], case .quote(let said) = blocks[5],
            case .code(let code) = blocks[6], case .table(let rows) = blocks[7], case .line = blocks[8]
        else { return XCTFail("\(blocks)") }
        XCTAssertEqual(plain(title), "Boats")
        XCTAssertEqual(plain(words).trimmingCharacters(in: .whitespaces), "Some words go on.")
        XCTAssertEqual(plain(one), "one")
        XCTAssertEqual(plain(deep), "deep")
        XCTAssertEqual(plain(said), "said")
        XCTAssertEqual(code, "code\n  more")
        XCTAssertEqual(rows.map { $0.map(plain) }, [["a", "b"], ["1", ""]])
    }

    func testOnlyPicturesThatAreHereAreShown() throws {
        try picture("left/boat.png")
        try make("left/README.md", "![Boat](boat.png) and ![far](https://example.org/a.png)")
        let readme = try XCTUnwrap(Readme("README.md", at: joined(left, "README.md"), in: left))
        let pictures = readme.blocks.filter { if case .picture = $0 { true } else { false } }
        XCTAssertEqual(pictures.count, 1, "\(readme.blocks)")
        XCTAssertNil(Readme("README", at: joined(left, "boat.png"), in: left))
    }

    func testTheReadmeStandsBelowTheFiles() async throws {
        XCTAssertFalse(list.readme.hasText)
        window.setContentSize(NSSize(width: 1100, height: 800))
        try make("left/Alpha/README.md", "# The Work")
        controller.active.open(joined(left, "Alpha"))
        try await until("it is read") { list.readme.hasText }
        window.contentView?.layoutSubtreeIfNeeded()
        list.placeReadme()
        XCTAssertFalse(list.readme.isHidden)
        let last = list.tableView.rect(ofRow: list.shownCount - 1)
        XCTAssertGreaterThan(
            list.readme.frame.minY, list.view.convert(NSPoint(x: 0, y: last.maxY), from: list.tableView).y)
        try make("left/Alpha/README.md", "New words\n\nand more")
        try await until("it is read again") { list.readme.text?.blocks.count == 2 }
        store.settings.readmeShown = false
        try await until("nobody wants it") { !list.readme.hasText }
        store.settings.readmeShown = true
        try await until("somebody wants it") { list.readme.hasText }
        controller.active.goUp()
        try await until("the folder above has none") { !list.readme.hasText && list.readme.isHidden }
    }

    // MARK: Sizes in the list

    func testSizesAreCalculated() async throws {
        try fill("left/beta/file", 3000)
        // The folder has changed by that, and the list has to know it before.
        let before = list.listing
        controller.active.reread()
        try await until("the list knows it") { list.listing !== before }
        XCTAssertNil(size("beta"))
        XCTAssertTrue(controller.commands.run("file.sizes"))
        try await until("they are known") { size("beta") == 3000 && size("Alpha") == 4 }
        // Sorted by size, the rows find their places at the end.
        try fill("left/big/file", 200_000, in: "left/big")
        try await until("it is there") { names().contains("big") }
        XCTAssertNil(size("big"))
        list.sort(by: .size, ascending: false)
        XCTAssertEqual(names().first, "beta")
        XCTAssertTrue(controller.commands.run("file.sizes"))
        try await until("the largest is the first") { names().first == "big" }
        XCTAssertEqual(size("big"), 200_000)
        // A new file in a folder makes its old size wrong.
        try fill("left/big/more", 1)
        try make("left/new.txt")
        try await until("it is there") { names().contains("new.txt") }
        XCTAssertNil(size("big"))
        XCTAssertEqual(size("beta"), 3000)
    }

    func testOnlyTheSelectedOnesIfThereAreSome() async throws {
        try fill("left/beta/file", 3000)
        list.changeMarks { listing in
            listing.markAll(.none)
            ["beta", "one.txt"].compactMap(listing.find).forEach { listing.mark($0, true) }
        }
        XCTAssertTrue(controller.commands.run("file.sizes"))
        try await until("it is known") { size("beta") == 3000 && controller.active.sizes?.isDone == true }
        XCTAssertNil(size("Alpha"))
        XCTAssertEqual(list.listing?.marks.bytes, 3010)
    }

    func testSizesCanComeByThemselves() async throws {
        store.settings.sizesCounted = true
        try await until("they are known") { size("Alpha") == 4 && size("beta") == 0 }
        controller.active.open(joined(left, "Alpha"))
        try await until("also in the next folder") { size("inside") == 0 }
        // While something is being counted, more comes.
        for number in 0..<5 { try fill("left/Alpha/more\(number)/file", 10, in: "left/Alpha/more\(number)") }
        try await until("also what is new") { (0..<5).allSatisfy { size("more\($0)") == 10 } }
    }

    // MARK: Small pictures

    func testPhotosShowWhatIsInThem() async throws {
        try picture("left/boat.png")
        try await until("it is there") { names().contains("boat.png") }
        let contents = { [self] (name: String) in
            list.contents(ofRow: names().firstIndex(of: name) ?? 0)
        }
        try await until("its picture is made", seconds: 30) { contents("boat.png").picture != nil }
        XCTAssertNil(contents("one.txt").picture)
        store.settings.picturesShown = false
        try await until("nobody wants it") { contents("boat.png").picture == nil }
    }

    // MARK: Files

    private func fill(_ path: String, _ size: Int, in folder: String) throws {
        try make(folder: folder)
        try fill(path, size)
    }

    private func picture(_ path: String) throws {
        let image = try XCTUnwrap(
            NSBitmapImageRep(
                bitmapDataPlanes: nil, pixelsWide: 80, pixelsHigh: 40, bitsPerSample: 8, samplesPerPixel: 4,
                hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0))
        for x in 0..<80 { for y in 0..<40 { image.setColor(.systemBlue, atX: x, y: y) } }
        let data = try XCTUnwrap(image.representation(using: .png, properties: [:]))
        try data.write(to: URL(fileURLWithPath: joined(root, path)))
    }
}
