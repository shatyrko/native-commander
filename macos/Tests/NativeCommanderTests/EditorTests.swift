import AppKit
import XCTest

@testable import NativeCommander

/// Texts that are changed in the preview or in a window of their own.
@MainActor
final class EditorTests: WindowTestCase {
    private var editor: TextEditor { controller.editors[0] }
    private var host: NSWindow { editor.window! }

    private func prepare() async throws {
        try make("left/notes.txt", "one\r\ntwo\r\n")
        try make("left/page.md", "# Title\n\nSome **bold** words.\n\n- first\n- second\n")
        try make("left/code.py", "def one():\n  return 1\n")
        let files: Set = ["notes.txt", "page.md", "code.py"]
        try await until("the files are there") { files.isSubset(of: names()) }
    }

    /// Begins to write in a window of its own.
    private func edit(_ name: String) async throws {
        list.setCursor(name)
        XCTAssertTrue(controller.commands.run("file.editHere"))
        try await until("the text is there") { controller.editorWindows.first?.editor.isOpen == true }
        XCTAssertTrue(host.firstResponder === editor.textView)
    }

    private func write(_ text: String) {
        editor.textView.insertText(text, replacementRange: editor.textView.selectedRange())
    }

    /// The keys go to the window with the text.
    private func key(_ text: String) {
        guard let key = Key(text), let event = event(key) else { return XCTFail("No such key: \(text)") }
        if !host.performKeyEquivalent(with: event) { host.firstResponder?.keyDown(with: event) }
    }

    private func answer(_ answer: NSApplication.ModalResponse, _ window: NSWindow? = nil) async throws {
        let window = window ?? host
        try await until("the question comes") { window.attachedSheet != nil }
        window.endSheet(window.attachedSheet!, returnCode: answer)
        try await until("the question goes") { window.attachedSheet == nil }
    }

    // MARK: Writing and saving

    func testATextIsChangedInAWindow() async throws {
        try await prepare()
        try await edit("notes.txt")
        XCTAssertFalse(editor.isUnsaved)
        write("zero ")
        XCTAssertTrue(editor.isUnsaved)
        XCTAssertTrue(host.isDocumentEdited)
        XCTAssertEqual(text("left/notes.txt"), "one\r\ntwo\r\n")
        key("cmd+s")
        try await until("it is saved") { !editor.isUnsaved }
        // The ends of the lines are still those of Windows.
        XCTAssertEqual(text("left/notes.txt"), "zero one\r\ntwo\r\n")
        XCTAssertFalse(host.isDocumentEdited)
        key("cmd+z")
        XCTAssertTrue(editor.isUnsaved)
        key("shift+cmd+z")
        XCTAssertFalse(editor.isUnsaved)
        // These would delete or copy the file.
        for name in ["f5", "f8", "cmd+delete"] { key(name) }
        XCTAssertTrue(exists("left/notes.txt"))
        XCTAssertFalse(exists("right/notes.txt"))
        editor.forget()
        key("cmd+w")
        try await until("the window has gone") { controller.editorWindows.isEmpty }
        XCTAssertTrue(window.isVisible)
    }

    func testNothingIsLostWithoutAQuestion() async throws {
        try await prepare()
        try await edit("notes.txt")
        write("A")
        key("cmd+w")
        try await answer(.alertSecondButtonReturn)
        XCTAssertEqual(controller.editorWindows.count, 1)
        XCTAssertTrue(editor.isUnsaved)
        key("cmd+w")
        try await answer(.alertFirstButtonReturn)
        try await until("the window has gone") { controller.editorWindows.isEmpty }
        XCTAssertEqual(text("left/notes.txt"), "Aone\r\ntwo\r\n")

        try await edit("notes.txt")
        write("B")
        key("cmd+w")
        try await answer(.alertThirdButtonReturn)
        try await until("the window has gone") { controller.editorWindows.isEmpty }
        XCTAssertEqual(text("left/notes.txt"), "Aone\r\ntwo\r\n")
    }

    func testTheProgramAsksBeforeItEnds() async throws {
        try await prepare()
        try await edit("notes.txt")
        write("A")
        var hasEnded = false
        controller.endProgram = { hasEnded = true }
        XCTAssertFalse(controller.mayQuit())
        try await answer(.alertSecondButtonReturn, window)
        XCTAssertTrue(editor.isUnsaved)
        XCTAssertFalse(hasEnded)
        XCTAssertFalse(controller.mayQuit())
        try await answer(.alertFirstButtonReturn, window)
        try await until("the program ends") { hasEnded }
        XCTAssertEqual(text("left/notes.txt"), "Aone\r\ntwo\r\n")
        XCTAssertTrue(controller.mayQuit())
    }

    func testThePreviewKeepsWhatIsNotSaved() async throws {
        try await prepare()
        controller.showPreview(true)
        list.setCursor("notes.txt")
        controller.commands.run("file.editHere")
        try await until("the text is in the preview") { controller.preview.editor?.isOpen == true }
        XCTAssertTrue(controller.editorWindows.isEmpty)
        window.layoutIfNeeded()
        try await until("it has the keys") { window.firstResponder === editor.textView }
        write("A")
        list.setCursor("two.txt")
        controller.lookBeside()
        XCTAssertEqual(controller.preview.editor?.path, joined(left, "notes.txt"))
        editor.save()
        try await until("it is saved") { !editor.isUnsaved }
        XCTAssertEqual(text("left/notes.txt"), "Aone\r\ntwo\r\n")
        // Once it is saved, the preview goes with the cursor again.
        controller.lookBeside()
        XCTAssertNil(controller.preview.editor)

        list.setCursor("notes.txt")
        controller.commands.run("file.editHere")
        try await until("the text is there again") { controller.preview.editor?.isOpen == true }
        write("B")
        // The preview goes away, and what is not saved gets a window.
        controller.showPreview(false)
        XCTAssertNil(controller.preview.editor)
        XCTAssertEqual(controller.editorWindows.count, 1)
        XCTAssertEqual(editor.text, "BAone\ntwo\n")
        XCTAssertTrue(editor.isUnsaved)
    }

    func testEscapeLeadsBackToReading() async throws {
        try await prepare()
        controller.showPreview(true)
        list.setCursor("notes.txt")
        controller.commands.run("file.editHere")
        try await until("the text is there") { controller.preview.editor?.isOpen == true }
        controller.preview.editor?.onEscape()
        XCTAssertNil(controller.preview.editor)
        XCTAssertTrue(window.firstResponder === list.keyView)
    }

    func testSomebodyElseChangesTheFile() async throws {
        try await prepare()
        try await edit("notes.txt")
        // As long as nothing is written here, the text follows the file.
        try make("left/notes.txt", "other\n")
        editor.lookAgain()
        try await until("the new text is there") { editor.text == "other\n" }
        XCTAssertFalse(editor.isUnsaved)
        write("my ")
        try make("left/notes.txt", "theirs, and longer\n")
        key("cmd+s")
        try await answer(.alertSecondButtonReturn)
        XCTAssertEqual(text("left/notes.txt"), "theirs, and longer\n")
        XCTAssertTrue(editor.isUnsaved)
        key("cmd+s")
        try await answer(.alertFirstButtonReturn)
        try await until("mine is saved") { !editor.isUnsaved }
        XCTAssertEqual(text("left/notes.txt")?.hasPrefix("my"), true)

        write("X")
        try make("left/notes.txt", "the third text\n")
        key("cmd+s")
        try await answer(.alertThirdButtonReturn)
        try await until("the other one is there") { editor.text == "the third text\n" }
        XCTAssertFalse(editor.isUnsaved)

        write("X")
        try FileManager.default.removeItem(atPath: joined(left, "notes.txt"))
        key("cmd+s")
        try await answer(.alertFirstButtonReturn)
        try await until("the file is there again") { text("left/notes.txt")?.contains("X") == true }
    }

    func testAProblemKeepsTheText() async throws {
        try await prepare()
        try await edit("notes.txt")
        write("A")
        let files = FileManager.default
        try files.setAttributes([.posixPermissions: 0o400], ofItemAtPath: joined(left, "notes.txt"))
        try files.setAttributes([.posixPermissions: 0o500], ofItemAtPath: left)
        defer { try? files.setAttributes([.posixPermissions: 0o700], ofItemAtPath: left) }
        key("cmd+s")
        try await answer(.alertFirstButtonReturn)
        XCTAssertTrue(editor.isUnsaved)
        XCTAssertEqual(text("left/notes.txt"), "one\r\ntwo\r\n")
        XCTAssertEqual(editor.text, "Aone\ntwo\n")
    }

    func testOnlyWholeTextsCanBeChanged() async throws {
        let contents: [(String, Data)] = [
            ("another alphabet", Data([0x47, 0x72, 0xfc, 0xdf, 0x65, 0x0a])), ("no text", Data(count: 100)),
            ("an endless line", Data(repeating: 0x78, count: 30_000)),
            ("too long", Data(String(repeating: "line\n", count: 500_000).utf8)),
        ]
        for (what, data) in contents {
            let file = joined(root, "strange.txt")
            try data.write(to: URL(fileURLWithPath: file))
            let editor = TextEditor(file)
            let problem = await editor.open()
            XCTAssertNotNil(problem, what)
            XCTAssertFalse(editor.isOpen, what)
        }
        XCTAssertFalse(TextFile.mayBeText("photo.jpg"))
        XCTAssertFalse(TextFile.mayBeText("letter.rtf"))
        for name in ["notes.txt", "Makefile", "a.py", "a.strange", ".zshrc"] {
            XCTAssertTrue(TextFile.mayBeText(name), name)
        }
    }

    // MARK: Markdown and programs

    private func size(_ line: Int, _ place: Int) -> CGFloat {
        let lines = editor.text.components(separatedBy: "\n")
        let start = lines[..<line].reduce(0) { $0 + ($1 as NSString).length + 1 }
        let font = editor.textView.textStorage?.attribute(.font, at: start + place, effectiveRange: nil)
        return (font as? NSFont)?.pointSize ?? 0
    }

    private func line(_ number: Int) -> String { editor.text.components(separatedBy: "\n")[number] }

    private func go(_ line: Int, _ place: Int) {
        let lines = editor.text.components(separatedBy: "\n")
        let start = lines[..<line].reduce(0) { $0 + ($1 as NSString).length + 1 }
        editor.textView.setSelectedRange(NSRange(location: start + place, length: 0))
    }

    func testAPageShowsItsSignsOnlyWhereTheCursorIs() async throws {
        try await prepare()
        try await edit("page.md")
        XCTAssertTrue(editor.isPage)
        // The cursor is in the title.
        XCTAssertGreaterThan(size(0, 0), 20)
        XCTAssertEqual(size(2, 5), TextStyler.hidden)
        XCTAssertGreaterThan(size(2, 8), 10)
        go(2, 0)
        XCTAssertEqual(size(0, 0), TextStyler.hidden)
        XCTAssertGreaterThan(size(0, 3), 20)
        XCTAssertGreaterThan(size(2, 5), 10)
        XCTAssertFalse(editor.isUnsaved)
        // As it is written, nothing is hidden, and the steps are still known.
        write("X")
        editor.isSource = true
        XCTAssertGreaterThan(size(0, 0), 10)
        key("cmd+z")
        XCTAssertFalse(editor.isUnsaved)
        editor.isSource = false
        XCTAssertEqual(size(0, 0), TextStyler.hidden)
        XCTAssertEqual(editor.text, text("left/page.md"))
    }

    func testListsAndBoldWords() async throws {
        try await prepare()
        try await edit("page.md")
        go(5, 8)
        key("return")
        write("third")
        XCTAssertEqual(line(6), "- third")
        // Twice Return ends the list.
        key("return")
        XCTAssertEqual(line(7), "- ")
        key("return")
        XCTAssertEqual(line(7), "")
        write("9. nine")
        key("return")
        XCTAssertEqual(line(8), "10. ")
        write("ten")
        go(8, 5)
        key("cmd+b")
        XCTAssertEqual(line(8), "10. **ten**")
        key("cmd+i")
        XCTAssertEqual(line(8), "10. ***ten***")
        key("cmd+b")
        XCTAssertEqual(line(8), "10. *ten*")
        key("cmd+i")
        XCTAssertEqual(line(8), "10. ten")
    }

    func testProgramTextsKeepTheirSteps() async throws {
        try await prepare()
        try await edit("code.py")
        XCTAssertFalse(editor.isMarkdown)
        go(1, 10)
        key("return")
        write("x")
        XCTAssertEqual(line(2), "  x")
        go(2, 0)
        key("tab")
        XCTAssertEqual(line(2), "    x")
        key("cmd+a")
        key("tab")
        XCTAssertEqual(line(0), "  def one():")
        XCTAssertEqual(line(1), "    return 1")
        key("shift+tab")
        XCTAssertEqual(line(0), "def one():")
        XCTAssertEqual(line(1), "  return 1")
        // Words of the language have their color, and it comes back while somebody writes.
        let color = editor.textView.textStorage?.attribute(.foregroundColor, at: 0, effectiveRange: nil)
        XCTAssertNotEqual(color as? NSColor, Look.now.text)
        go(0, 0)
        write("'''")
        go(0, 3)
        XCTAssertEqual(line(0), "'''def one():")
    }

    func testMarkdownIsTakenApart() {
        // # for a sign, a letter for a kind, . for the rest.
        let texts = [
            ("## Two", "###..."), ("#tag", "...."), ("a **b** c", "..##b##.."), ("a * b * c", "........."),
            ("snake_case_name", "..............."), ("_it_ __bo__", "#ii#.##bb##"),
            ("***both***", "###mmmm###"), ("`a*b*` *c*", "#cccc#.#i#"),
            ("[a *b*](http://x_y_z)", "#ll#n################"), ("\\*no\\*", "#...#."),
            ("~~old~~", "##sss##"), ("- item", "LL...."), ("1. item", "LLL...."), ("> said", "QQpppp"),
            ("---", "ppp"),
        ]
        func sign(_ part: MarkdownLine.Part) -> String {
            if part.contains(.sign) { return "#" }
            if part == [.bold, .italic] { return "m" }
            if part == [.link, .italic] { return "n" }
            if part == [.pale, .bullet] { return "Q" }
            let kinds: [(MarkdownLine.Part, String)] = [
                (.bold, "b"), (.italic, "i"), (.code, "c"), (.link, "l"), (.struck, "s"), (.bullet, "L"),
                (.pale, "p"),
            ]
            return kinds.first { part.contains($0.0) }?.1 ?? "."
        }
        for (text, signs) in texts {
            XCTAssertEqual(MarkdownLine(text).parts.map(sign).joined(), signs, text)
        }
    }

    func testProgramsAreTakenApart() {
        func parts(_ text: String, _ language: String) -> [String] {
            var state = 0
            return text.components(separatedBy: "\n").flatMap { line -> [String] in
                let letters = Array(line.utf16)
                return CodeReader.read(letters, language, &state).map { found in
                    "\(found.part): " + String(decoding: letters[found.range], as: UTF16.self)
                }
            }
        }
        XCTAssertEqual(
            parts("let a = \"b\\\"c\" // d\n/* e\nf */ g(1.5)", "swift"),
            [
                "keyword: let", "string: \"b\\\"c\"", "comment: // d", "comment: /* e", "comment: f */",
                "number: 1.5",
            ])
        XCTAssertEqual(parts("echo $# # it", "shell"), ["keyword: echo", "comment: # it"])
        XCTAssertEqual(parts("{\"a\": \"b\", \"c\": true}", "json"), [
            "name: \"a\"", "string: \"b\"", "name: \"c\"", "keyword: true",
        ])
        XCTAssertEqual(parts("[part]\nkey = 1", "toml"), ["keyword: [part]", "name: key", "number: 1"])
        XCTAssertEqual(
            parts("<a href=\"b\">c</a><!-- d\ne -->", "markup"),
            ["keyword: a", "name: href", "string: \"b\"", "keyword: a", "comment: <!-- d", "comment: e -->"])
        XCTAssertEqual(CodeReader.language(of: "a.PY", ""), "python")
        XCTAssertEqual(CodeReader.language(of: "run", "#!/usr/bin/env node\n"), "javascript")
        XCTAssertNil(CodeReader.language(of: "notes.txt", "hello"))
        // Every language can be read.
        for name in CodeReader.languages.keys { _ = parts("a \"b\n'c # // <!-- d", name) }
    }
}
