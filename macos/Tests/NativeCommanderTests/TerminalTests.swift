import AppKit
import CNativeCommander
import XCTest

@testable import NativeCommander

/// The terminal below the panes, with a real shell in it.
@MainActor
final class TerminalTests: WindowTestCase {
    private var panel: TerminalPanel { controller.terminal }
    private var text: String { panel.current?.text ?? "(no terminal)" }
    private var isListFocused: Bool { window.firstResponder === list.keyView }
    private var folderOfShell: String { panel.current?.state().folder ?? "" }

    override func setUp() async throws {
        try await super.setUp()
        // The same shell everywhere, without the files of the person.
        try make("shell", "#!/bin/sh\nunset ENV\nPS1='% '\nexport PS1\nexec sh -i\n")
        try FileManager.default.setAttributes(
            [.posixPermissions: 0o700], ofItemAtPath: joined(root, "shell"))
        try make("left/it's b.txt", "xxx")
        try make(folder: "left/with space")
        store.settings.terminalShell = joined(root, "shell")
        controller.active.open(left)
        try await until("the new files are there") { names().contains("it's b.txt") }
    }

    /// The shell is ready for the next command.
    private var waits: Bool { text.trimmingCharacters(in: .whitespacesAndNewlines).hasSuffix("%") }

    private func openTerminal() async throws {
        controller.commands.run("terminal.toggle")
        XCTAssertNotNil(panel.current)
        try await until("the shell asks for a command") { waits }
    }

    private func write(_ text: String) {
        panel.current?.insertText(text, replacementRange: NSRange(location: NSNotFound, length: 0))
    }

    private func enter(_ command: String) {
        write(command)
        press("return")
    }

    private func isBusy() -> Bool { panel.current?.state().isBusy == true }

    private func isShown(_ pane: Int) -> Bool { !controller.panes[pane].view.isHiddenOrHasHiddenAncestor }

    // MARK: The panel

    func testOpensBelowThePanesAndTakesTheKeys() async throws {
        let before = controller.panes[0].view.frame.height
        try await openTerminal()
        XCTAssertTrue(controller.isTerminalShown)
        XCTAssertTrue(panel.hasKeys)
        XCTAssertLessThan(controller.panes[0].view.frame.height, before)
        XCTAssertEqual(folderOfShell, left)
        enter("echo hel''lo")
        try await until("the shell answers") { text.contains("\nhello") }
        // With the keys in it, the same command hides it, and the shell stays.
        press("ctrl+`")
        XCTAssertFalse(controller.isTerminalShown)
        XCTAssertTrue(isListFocused)
        XCTAssertEqual(controller.panes[0].view.frame.height, before)
        try await until("it is gone") { panel.isHidden }
        press("ctrl+`")
        XCTAssertFalse(panel.isHidden)
        XCTAssertTrue(panel.hasKeys)
        XCTAssertEqual(panel.tabCount, 1)
        XCTAssertTrue(text.contains("\nhello"))
        // From the files it only takes the keys.
        controller.active.takeKeys()
        press("ctrl+`")
        XCTAssertTrue(controller.isTerminalShown)
        XCTAssertTrue(panel.hasKeys)
    }

    func testLettersOfTheKeyboardArrive() async throws {
        try await openTerminal()
        type("echo word")
        press("return")
        try await until("the word is there") { text.contains("\nword") }
        // An accent and other alphabets, as the input system gives them.
        enter("echo é Привет 漢字")
        try await until("all alphabets") { text.contains("\né Привет") }
    }

    func testKeysBelongToTheProgram() async throws {
        try await openTerminal()
        enter("cat -v")
        try await until("cat runs") { isBusy() }
        press("f5", "tab", "escape", "ctrl+l")
        type("end")
        press("return")
        try await until("all keys have come") { text.contains("^[[15~") && text.contains("^[^Lend") }
        XCTAssertNil(window.attachedSheet)
        XCTAssertTrue(panel.hasKeys)
        // Nothing happens to the files that are selected in the pane.
        press("cmd+delete", "shift+cmd+n", "cmd+d")
        XCTAssertNil(window.attachedSheet)
        press("ctrl+c")
        try await until("cat has ended") { !isBusy() }
        XCTAssertTrue(exists("left/one.txt"))
        XCTAssertTrue(exists("left/Alpha"))
        // This one is for the window.
        press("ctrl+cmd+j")
        XCTAssertTrue(isListFocused)
        XCTAssertTrue(controller.isTerminalShown)
        press("ctrl+cmd+j")
        XCTAssertTrue(panel.hasKeys)
    }

    func testTheFolderGoesBothWays() async throws {
        try await openTerminal()
        controller.active.takeKeys()
        controller.active.open(joined(left, "with space"))
        try await opened()
        controller.commands.run("terminal.goHere")
        try await until("the shell has followed") { folderOfShell == joined(left, "with space") }
        try await until("the tab says so") { panel.titles == ["with space"] }
        panel.takeKeys()
        enter("cd ../beta")
        try await until("the shell is somewhere else") { folderOfShell == joined(left, "beta") }
        press("ctrl+cmd+e")
        try await until("the pane has followed") { controller.active.folder == joined(left, "beta") }
        XCTAssertTrue(isListFocused)
        // While something runs, nothing is typed into it.
        panel.takeKeys()
        enter("sleep 100")
        try await until("sleep runs") { panel.running == ["sleep"] }
        controller.active.open(left)
        try await opened()
        controller.commands.run("terminal.goHere")
        XCTAssertEqual(controller.bar.notice?.text.contains("sleep"), true)
        XCTAssertEqual(folderOfShell, joined(left, "beta"))
    }

    func testPathsAreWrittenSoThatTheShellReadsThem() async throws {
        try await openTerminal()
        write("cat ")
        controller.active.takeKeys()
        XCTAssertTrue(list.setCursor("it's b.txt"))
        controller.commands.run("terminal.insertPath")
        XCTAssertTrue(panel.hasKeys)
        press("return")
        try await until("the file is read") { text.contains("xxx") }

        // The same when they are dropped.
        enter("clear")
        try await until("the screen is empty") { waits && !text.contains("xxx") }
        write("cat ")
        let board = NSPasteboard(name: .init("native-commander-test-" + UUID().uuidString))
        defer { board.releaseGlobally() }
        board.clearContents()
        board.writeObjects([URL(fileURLWithPath: joined(left, "it's b.txt")) as NSURL])
        XCTAssertEqual(panel.current?.drop(board), true)
        press("return")
        try await until("the file is read again") { text.contains("xxx") }
    }

    func testSeveralTerminalsHaveTabs() async throws {
        try await openTerminal()
        enter("cd beta")
        try await until("the tab has the name of the folder") { panel.titles == ["beta"] }
        press("cmd+t")
        XCTAssertEqual(panel.tabCount, 2)
        XCTAssertEqual(controller.active.tabs.count, 1)
        XCTAssertEqual(panel.currentTab, 1)
        XCTAssertTrue(panel.hasKeys)
        try await until("the second shell is there") { waits }
        press("ctrl+tab")
        XCTAssertEqual(panel.currentTab, 0)
        XCTAssertTrue(window.firstResponder === panel.current)
        press("ctrl+shift+tab")
        XCTAssertEqual(panel.currentTab, 1)
        // A shell that ends takes its tab with it, and the last one the whole panel.
        enter("exit")
        try await until("one is left") { panel.tabCount == 1 }
        XCTAssertTrue(window.firstResponder === panel.current)
        XCTAssertEqual(panel.titles, ["beta"])
        press("ctrl+d")
        try await until("none is left") { panel.tabCount == 0 }
        XCTAssertFalse(controller.isTerminalShown)
        XCTAssertTrue(isListFocused)
        try await openTerminal()
        XCTAssertEqual(panel.tabCount, 1)
    }

    func testWhatRunsIsNotEndedWithoutAQuestion() async throws {
        try await openTerminal()
        enter("sleep 100")
        try await until("sleep runs") { panel.running == ["sleep"] }
        try await until("the tab says so") { panel.titles == ["sleep"] }
        press("cmd+w")
        try await answer(.alertSecondButtonReturn)
        XCTAssertEqual(panel.tabCount, 1)
        XCTAssertFalse(controller.mayQuit())
        try await answer(.alertSecondButtonReturn)
        XCTAssertEqual(panel.running, ["sleep"])

        press("cmd+w")
        try await answer(.alertFirstButtonReturn)
        try await until("the terminal is closed") { panel.tabCount == 0 }
        XCTAssertFalse(controller.isTerminalShown)
        XCTAssertTrue(controller.mayQuit())
    }

    private func answer(_ button: NSApplication.ModalResponse) async throws {
        try await until("there is a question") { window.attachedSheet != nil }
        try window.endSheet(XCTUnwrap(window.attachedSheet), returnCode: button)
        try await until("the question is gone") { window.attachedSheet == nil }
    }

    func testAShellThatIsNotThereIsExplained() async throws {
        store.settings.terminalShell = "/nowhere/shell"
        controller.commands.run("terminal.toggle")
        try await until("the reason is shown") { !panel.shownMessage.isEmpty }
        XCTAssertEqual(panel.tabCount, 1)
        type("nothing happens")
        panel.closeTab(0)
        XCTAssertFalse(controller.isTerminalShown)
        // One that is there, and gives up at once.
        store.settings.terminalShell = "/usr/bin/false"
        controller.commands.run("terminal.toggle")
        try await until("the end is explained") { panel.shownMessage.contains("shell") }
        XCTAssertEqual(panel.tabCount, 1)
    }

    func testCoversThePanes() async throws {
        try await openTerminal()
        let height = panel.frame.height
        press("ctrl+cmd+m")
        XCTAssertGreaterThan(panel.frame.height, height * 1.8)
        XCTAssertFalse(isShown(0) || isShown(1))
        XCTAssertTrue(panel.hasKeys)
        // Whoever goes to the files sees them.
        press("ctrl+cmd+j")
        XCTAssertTrue(isShown(0) && isShown(1))
        XCTAssertTrue(isListFocused)
        XCTAssertEqual(panel.frame.height, height)
        // Also from the files, and hiding it brings them back.
        controller.commands.run("terminal.large")
        XCTAssertFalse(isShown(0))
        controller.commands.run("terminal.toggle")
        XCTAssertTrue(isShown(0) && isShown(1))
        XCTAssertTrue(isListFocused)
    }

    func testItsHeightIsRemembered() async throws {
        try await openTerminal()
        controller.panesView.belowHeight = 330
        controller.panesView.onHeight()
        XCTAssertEqual(panel.frame.height, 330)
        close()
        try start(folders: false)
        try await opened()
        XCTAssertTrue(controller.isTerminalShown)
        XCTAssertEqual(panel.frame.height, 330)
        XCTAssertEqual(panel.tabCount, 1)
        // The files have the keys after the start.
        XCTAssertTrue(isListFocused)
    }

    // MARK: The text

    /// The middle of a letter on the screen, in the window.
    private func place(of wanted: String) throws -> NSPoint {
        let view = try XCTUnwrap(panel.current)
        let lines = text.components(separatedBy: "\n")
        let row = try XCTUnwrap(lines.lastIndex { $0.contains(wanted) })
        let start = try XCTUnwrap(lines[row].range(of: wanted)).lowerBound
        let column = lines[row].distance(from: lines[row].startIndex, to: start)
        let cell = view.cellRect(column, row)
        return view.convert(NSPoint(x: cell.midX, y: cell.midY), to: nil)
    }

    private func click(_ wanted: String, _ flags: NSEvent.ModifierFlags = [], times: Int = 1) throws {
        let place = try place(of: wanted)
        for count in 1...times {
            for type in [NSEvent.EventType.leftMouseDown, .leftMouseUp] {
                let event = try XCTUnwrap(
                    NSEvent.mouseEvent(
                        with: type, location: place, modifierFlags: flags, timestamp: 0,
                        windowNumber: window.windowNumber, context: nil, eventNumber: 0, clickCount: count,
                        pressure: 1))
                if type == .leftMouseDown { panel.current?.mouseDown(with: event) }
                if type == .leftMouseUp { panel.current?.mouseUp(with: event) }
            }
        }
    }

    func testTextIsSelectedCopiedAndPasted() async throws {
        try await openTerminal()
        enter("clear; echo one two three")
        try await until("the words are there") { text.hasPrefix("one two three") && waits }
        try click("two")
        try await Task.sleep(for: .milliseconds(30))
        XCTAssertEqual(panel.current?.hasSelection, false)
        // Two quick clicks take a word.
        try click("two", times: 2)
        try await until("the word is selected") { panel.current?.hasSelection == true }
        press("cmd+c")
        XCTAssertEqual(NSPasteboard.general.string(forType: .string), "two")
        write("echo ")
        press("cmd+v", "return")
        try await until("it is pasted") { text.contains("\ntwo") && waits }
        // Whoever types selects no more.
        press("cmd+a")
        try await until("everything is selected") { panel.current?.hasSelection == true }
        type("x")
        try await until("nothing is selected") { panel.current?.hasSelection == false }
    }

    func testScrollsBackAndIsSearched() async throws {
        try await openTerminal()
        enter("i=0; while [ $i -lt 300 ]; do i=$((i+1)); echo line $i.; done")
        try await until("all lines are there") { text.contains("line 300.") && waits }
        XCTAssertFalse(text.contains("line 200."))
        press("shift+home")
        try await until("the first line") { text.contains("line 1.") }
        // The scroller goes the same way.
        let scroll = try XCTUnwrap(panel.current?.subviews.first as? NSScrollView)
        XCTAssertEqual(scroll.contentView.bounds.minY, 0)
        scroll.contentView.scroll(to: NSPoint(x: 0, y: 100 * panel.current!.glyphs.cell.height))
        try await until("the lines there") { text.hasPrefix("line ") && text.contains("line 105.") }
        type("x")
        try await until("the last line") { text.contains("line 300.") }

        press("cmd+f")
        XCTAssertTrue(panel.isSearching)
        XCTAssertTrue(panel.hasKeys)
        search("line 77.")
        try await until("the line is found") { text.contains("line 77.") }
        XCTAssertFalse(panel.isNotFoundShown)
        search("nowhere")
        XCTAssertTrue(panel.isNotFoundShown)
        panel.endSearch()
        XCTAssertTrue(window.firstResponder === panel.current)
        XCTAssertFalse(panel.isNotFoundShown)
    }

    private func search(_ text: String) {
        panel.searchField.stringValue = text
        panel.searchField.sendAction(panel.searchField.action, to: panel.searchField.target)
    }

    func testAClickWithCommandFollowsALink() async throws {
        var visited: [String] = []
        controller.openAddress = { visited.append($0.absoluteString) }
        try await openTerminal()
        enter("clear; ls -1; echo 'see https://example.org/a?b=c.'; echo go")
        try await until("everything is written") { text.contains("\ngo") && waits }
        try click("example")
        try await Task.sleep(for: .milliseconds(50))
        XCTAssertEqual(visited, [])
        try click("example", .command)
        try await until("the address is opened") { visited == ["https://example.org/a?b=c"] }

        // The name has a blank in it.
        try click("b.txt", .command)
        try await until("the file is shown") { cursor == "it's b.txt" && isListFocused }
        try click("with space", .command)
        try await until("the folder is opened") {
            controller.active.folder == joined(left, "with space") && !controller.active.isReading
        }
        // Nothing is there under these words.
        try click("see", .command)
        try await Task.sleep(for: .milliseconds(100))
        XCTAssertEqual(controller.active.folder, joined(left, "with space"))
        XCTAssertEqual(visited.count, 1)
    }

    func testEveryColorCanBeRead() {
        for (name, isDark) in [(NSAppearance.Name.aqua, false), (.darkAqua, true)] {
            var palette = NcPalette()
            NSAppearance(named: name)?.performAsCurrentDrawingAppearance {
                palette = TerminalColors.palette(isDark: isDark)
            }
            let ground = palette.background
            XCTAssertGreaterThanOrEqual(TerminalColors.contrast(palette.foreground, ground), 5)
            let named = withUnsafeBytes(of: palette.named) { Array($0.bindMemory(to: RGB.self)) }
            XCTAssertEqual(named.count, 16)
            for (index, color) in named.enumerated() where index > 0 || !isDark {
                XCTAssertGreaterThanOrEqual(
                    TerminalColors.contrast(color, ground), index == 8 ? 3 : 3.8, "\(name.rawValue) \(index)")
            }
        }
    }

    /// Everything that can be drawn is drawn once, so that nothing in there can end the program.
    func testDrawsEveryKindOfText() async throws {
        try await openTerminal()
        try make(
            "left/all",
            "\u{1b}[1mbold\u{1b}[0m \u{1b}[3mitalic\u{1b}[0m \u{1b}[4mline\u{1b}[0m \u{1b}[4:3mwave\u{1b}[0m "
                + "\u{1b}[21mtwo\u{1b}[0m \u{1b}[4:4mdots\u{1b}[0m \u{1b}[9mout\u{1b}[0m \u{1b}[7mback\u{1b}[0m\n"
                + "┌─┬─┐ ╔═╦═╗ ╭─╮ ┏━┓ ▀▄█ ░▒▓ 漢字 👍 e\u{301} 👩‍👩‍👧 \u{e0b0}\n")
        enter("clear; cat all; echo go")
        try await until("everything is written") { text.contains("\ngo") && waits }
        let view = try XCTUnwrap(panel.current)
        let picture = try XCTUnwrap(view.bitmapImageRepForCachingDisplay(in: view.bounds))
        view.cacheDisplay(in: view.bounds, to: picture)
        var colors: Set<String> = []
        for x in stride(from: 0, to: picture.pixelsWide, by: 3) {
            for y in stride(from: 0, to: picture.pixelsHigh, by: 3) {
                if let color = picture.colorAt(x: x, y: y) { colors.insert("\(color)") }
            }
        }
        XCTAssertGreaterThan(colors.count, 3)
    }
}
