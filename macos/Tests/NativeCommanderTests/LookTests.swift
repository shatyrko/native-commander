import AppKit
import SQLite3
import XCTest

@testable import NativeCommander

/// Files that Quick Look cannot show, or not well: the pages that the program writes for them.
@MainActor
final class LookTests: WindowTestCase {
    private func page(_ name: String, _ text: String) throws -> String {
        try make("files/" + name, text)
        return try page(of: name)
    }

    /// The HTML text that Quick Look gets for a file.
    private func page(of name: String) throws -> String {
        let look = LookPage.look(at: joined(root, "files/" + name), named: name, .init())
        guard case .page(let place) = look else { throw CocoaError(.fileReadUnknown) }
        return try String(contentsOfFile: place, encoding: .utf8)
    }

    private func isShownByTheSystem(_ name: String, _ text: String) throws -> Bool {
        try make("files/" + name, text)
        return LookPage.look(at: joined(root, "files/" + name), named: name, .init()) == .file
    }

    private func check(_ page: String, has parts: String..., line: UInt = #line) {
        for part in parts { XCTAssertTrue(page.contains(part), "\(part) is not in \(page)", line: line) }
    }

    func testTheSystemShowsWhatItKnows() throws {
        for name in ["a.txt", "a.docx", "a.html", "a.svg", "a.pdf", "a.csv", "a.jpg", "a.mp4", "a.stl", "a.heic"] {
            XCTAssertFalse(LookPage.isPossible(name), name)
        }
        let others = [
            "a.md", "a.py", "a.ts", "a.json", "a.epub", "a.ods", "a.zip", "a.deb", "a.sqlite", "a.glb", "a.log",
            "Makefile", "LICENSE", "a.strange", ".zshrc",
        ]
        for name in others { XCTAssertTrue(LookPage.isPossible(name), name) }
        // A film may have the ending of a program, and a damaged file is still a file.
        XCTAssertTrue(try isShownByTheSystem("film.ts", "G\0\0\0\u{1}\u{2}"))
        XCTAssertTrue(try isShownByTheSystem("broken.epub", "\0\u{1}no book"))
        XCTAssertTrue(try isShownByTheSystem("empty.md", ""))
        XCTAssertEqual(LookPage.look(at: root, named: "folder", .init()), .file)
        XCTAssertEqual(LookPage.look(at: "/nowhere/a.md", named: "a.md", .init()), .file)
    }

    func testMarkdownIsAPage() throws {
        let html = try page(
            "a.md",
            """
            ---
            tags: harbour
            ---
            # Harbour & sea < land

            Some **bold** and *thin* `code` with a [link](https://example.com/a?b&c), and [one](javascript:alert(1)).

            - first
              1. inside

            > said

            | a | b |
            |---|---|
            | 1 | 2 |

            ```
            x < y
            ```
            <script>alert(1)</script>
            """)
        check(
            html, has: "<h1>Harbour &amp; sea &lt; land</h1>", "<strong>bold</strong>", "<em>thin</em>", "<code>code</code>",
            "<a href=\"https://example.com/a?b&amp;c\">link</a>", "<blockquote>said</blockquote>", "<th>a</th>",
            "<td>2</td>", "<pre class=code>x &lt; y</pre>", "<pre class=facts>tags: harbour</pre>", ">•</span>first",
            ">1.</span>inside")
        XCTAssertFalse(html.contains("<script"))
        XCTAssertFalse(html.contains("href=\"javascript"))
    }

    func testProgramsHaveTheirColors() throws {
        check(
            try page("a.py", "def one():  # <1>\n    return \"a\"\n"),
            has: "<span class=keyword>def</span> <span class=name>one</span>():",
            "<span class=comment># &lt;1&gt;</span>\n    <span class=keyword>return</span>",
            "<span class=string>&quot;a&quot;</span>")
        // JSON of a program is all on one line.
        let tidied = try page("a.json", "{\"a\":[1,2],\"b\":{\"c\":true}}")
        check(tidied, has: "<span class=name>&quot;a&quot;</span>", "<span class=keyword>true</span>")
        XCTAssertGreaterThan(tidied.components(separatedBy: "<pre>")[1].components(separatedBy: "\n").count, 5)
        check(try page("LICENSE", "All <rights>"), has: "<pre class=wrap>All &lt;rights&gt;</pre>")
    }

    func testALogOpensAtItsEnd() throws {
        let lines = (1...60_000).map { "line \($0)" }.joined(separator: "\n")
        let html = try page("server.log", lines)
        check(html, has: "<body class=end>", "line 60000</pre>", "This is the end of the file.")
        XCTAssertFalse(html.contains("line 1\n"))
        let beginning = try page("notes.strange", lines)
        check(beginning, has: "line 1\n", "This is only the beginning of the file.")
        XCTAssertFalse(beginning.contains("line 60000"))
    }

    func testADatabaseShowsItsTables() throws {
        try make(folder: "files")
        var database: OpaquePointer?
        XCTAssertEqual(sqlite3_open(joined(root, "files/boats.sqlite"), &database), SQLITE_OK)
        let commands = """
            CREATE TABLE boats(name TEXT, length REAL);
            INSERT INTO boats VALUES ('Anna | <b>', 7.5), ('Berta', 12);
            CREATE TABLE people(name TEXT);
            INSERT INTO people VALUES ('Eve');
            """
        XCTAssertEqual(sqlite3_exec(database, commands, nil, nil, nil), SQLITE_OK)
        sqlite3_close(database)
        check(
            try page(of: "boats.sqlite"), has: "<h3>boats", "<h3>people", "<td>Anna | &lt;b&gt;</td>",
            "<td class=number>7.5</td>", "<td>Eve</td>")
    }

    func testAnArchiveSaysWhatIsInIt() throws {
        try make("files/trip/one.txt", String(repeating: "x", count: 3000))
        try make("files/trip/two.txt", "y")
        try make("files/list.txt", "z")
        let packer = Process()
        packer.executableURL = URL(fileURLWithPath: "/usr/bin/tar")
        packer.arguments = ["-czf", joined(root, "files/trip.tar.gz"), "-C", joined(root, "files"), "trip", "list.txt"]
        try packer.run()
        packer.waitUntilExit()
        check(try page(of: "trip.tar.gz"), has: "3 files in 1 folder", "<td>trip/</td>", "<td>list.txt</td>")
    }

    func testTablesAreFoundInMarkdown() {
        let sheets = LookPage.Sheet.all(
            in: "## One\n\n| a | b\\|c |\n|---|---|\n| 1 | x<br>y |\n| 2,5 | |\n\n… more\n\n"
                + "## Two\n\n| d |\n|---|\n")
        XCTAssertEqual(sheets.map(\.name), ["One", "Two"])
        XCTAssertEqual(sheets[0].rows, [["a", "b|c"], ["1", "x y"], ["2,5", ""]])
        XCTAssertEqual(sheets.map(\.isCut), [true, false])
        XCTAssertEqual(sheets[0].numbers, [0])
        XCTAssertEqual(sheets[1].rows, [["d"]])
    }

    /// One triangle.
    private func makeModel(_ path: String) throws {
        let places: [Float] = [0, 0, 0, 1, 0, 0, 0, 1, 0]
        let data = places.withUnsafeBytes { Data($0) }.base64EncodedString()
        try make(
            path,
            """
            {"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
             "meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],
             "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}],
             "bufferViews":[{"buffer":0,"byteLength":36}],
             "buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,\(data)"}]}
            """)
    }

    func testAModelCanBeTurned() async throws {
        try makeModel("left/thing.gltf")
        controller.showPreview(true)
        list.setCursor("one.txt")
        try await until("the file is there") { list.listing?.find("thing.gltf") != nil }
        list.setCursor("thing.gltf")
        try await until("the model is shown") {
            if case .model = controller.preview.contents { true } else { false }
        }
        guard case .model(let model) = controller.preview.contents else { return }
        XCTAssertEqual(model.triangles, 1)
        let picture = try XCTUnwrap(model.drawn(Model3D.usual, width: 80, height: 60))
        XCTAssertEqual([picture.width, picture.height], [80, 60])
        let view = ModelSurface(frame: NSRect(x: 0, y: 0, width: 80, height: 60))
        view.model = model
        view.turn(across: 0.25, along: 0.9)
        XCTAssertEqual(view.looks.tilt, .pi / 2, accuracy: 0.001)
        view.zoom(1000)
        XCTAssertEqual(view.looks.zoom, 60)
        XCTAssertFalse(view.looks.is_fine)
        try await until("it is drawn with smooth edges") { view.looks.is_fine }
        // The panel of Quick Look gets a picture.
        let place = LookPage.place(for: joined(left, "thing.gltf"), named: "thing.gltf", .init())
        XCTAssertNotNil(NSImage(contentsOfFile: place))
    }

    func testThePreviewAndQuickLookGetThePage() async throws {
        try make("left/notes.md", "# Harbour")
        try await until("the file is there") { list.listing?.find("notes.md") != nil }
        controller.showPreview(true)
        list.setCursor("one.txt")
        try await until("a plain text is shown as it is") {
            controller.preview.contents == .at(joined(left, "one.txt"))
        }
        list.setCursor("notes.md")
        func shown() -> String? {
            if case .at(let place) = controller.preview.contents { place } else { nil }
        }
        try await until("the page is shown") { shown()?.hasSuffix(".html") == true }
        let before = shown()
        try make("left/notes.md", "# Another harbour")
        try await until("the new page is shown") { shown()?.hasSuffix(".html") == true && shown() != before }

        let item = try XCTUnwrap(controller.previewPanel(nil, previewItemAt: 0) as? OutsidePreview)
        XCTAssertEqual(item.previewItemTitle, "notes.md")
        try await until("Quick Look has its page") { item.place?.pathExtension == "html" }
        XCTAssertTrue(controller.previewPanel(nil, previewItemAt: 0) as? OutsidePreview === item)
        list.setCursor("one.txt")
        XCTAssertEqual((controller.previewPanel(nil, previewItemAt: 0) as? NSURL)?.lastPathComponent, "one.txt")
    }
}
