import AppKit
import XCTest

@testable import NativeCommander

/// A window of its own for every test, with folders and settings that nobody else uses.
@MainActor
class WindowTestCase: XCTestCase {
    private(set) var root = ""
    private(set) var controller: MainWindowController!
    private(set) var store: Store!

    var left: String { joined(root, "left") }
    var right: String { joined(root, "right") }
    var window: NSWindow { controller.window! }
    var list: FileTable { controller.table }

    override func setUp() async throws {
        _ = NSApplication.shared
        NSApplication.shared.setActivationPolicy(.accessory)
        // The system draws them with the graphics chip, which a computer without a screen may not have.
        MainWindowController.popoversMove = false
        // The notes of the person at this computer are nobody's business.
        MainWindowController.listOfVaults = "/nowhere/obsidian.json"
        let folder = NSTemporaryDirectory() + "native-commander-test-" + UUID().uuidString
        // The folder with its real name: /var is a link on macOS.
        try FileManager.default.createDirectory(atPath: folder, withIntermediateDirectories: true)
        root = String(cString: realpath(folder, nil))
        for folder in ["left/Alpha/inside", "left/beta", "right"] { try make(folder: folder) }
        for (name, size) in [("one.txt", 10), ("two.txt", 2000), ("three.jpg", 300), (".hidden", 1)] {
            try make("left/" + name, String(repeating: "x", count: size))
        }
        try make("left/Alpha/deep.txt", "deep")
        try start { $0.askBeforeCopy = false }
        try await opened()
    }

    override func tearDown() async throws {
        close()
        // Everything in it was made by the test.
        try? FileManager.default.removeItem(atPath: root)
    }

    func start(_ change: (inout Settings) -> Void = { _ in }, folders: Bool = true) throws {
        store = Store(folder: joined(root, "settings"))
        change(&store.settings)
        controller = MainWindowController(store: store)
        controller.showWindow(nil)
        controller.start(folders: folders ? [left, right] : [])
    }

    func close() {
        guard let controller else { return }
        controller.mayQuitNow = true
        if let sheet = window.attachedSheet { window.endSheet(sheet) }
        controller.end()
        window.orderOut(nil)
        self.controller = nil
    }

    // MARK: Files

    func make(folder: String) throws {
        try FileManager.default.createDirectory(
            atPath: joined(root, folder), withIntermediateDirectories: true)
    }

    /// Its folder is made too.
    func make(_ path: String, _ text: String = "text") throws {
        try make(folder: parentOf(path))
        try text.write(toFile: joined(root, path), atomically: false, encoding: .utf8)
    }

    func exists(_ path: String) -> Bool { FileManager.default.fileExists(atPath: joined(root, path)) }

    func text(_ path: String) -> String? {
        try? String(contentsOfFile: joined(root, path), encoding: .utf8)
    }

    // MARK: Waiting

    /// Waits until something is true, and says what was missing if it never is.
    func until(
        _ what: String, seconds: Double = 10, file: StaticString = #filePath, line: UInt = #line,
        _ check: () -> Bool
    ) async throws {
        let end = Date().addingTimeInterval(seconds)
        while !check() {
            if Date() > end {
                XCTFail("Never happened: \(what)", file: file, line: line)
                throw CancellationError()
            }
            try await Task.sleep(for: .milliseconds(10))
        }
    }

    func opened(file: StaticString = #filePath, line: UInt = #line) async throws {
        try await until("both folders are read", file: file, line: line) {
            controller.panes.allSatisfy { !$0.isReading }
        }
    }

    func quiet(file: StaticString = #filePath, line: UInt = #line) async throws {
        try await until("all jobs are over", file: file, line: line) {
            // A look can start a copy that has been waiting, and only the next one shows its job.
            let wasQuiet = controller.quiet.isEmpty
            controller.operations.look()
            return wasQuiet && !controller.operations.jobs.contains(where: \.isActive)
        }
    }

    // MARK: The list

    func names(_ table: FileTable? = nil) -> [String] {
        guard let listing = (table ?? list).listing else { return [] }
        return (0..<listing.count).compactMap { listing[$0]?.name }
    }

    func marked(_ table: FileTable? = nil) -> [String] {
        guard let listing = (table ?? list).listing else { return [] }
        return listing.markedRows.compactMap { listing[$0]?.name }
    }

    var cursor: String? { list.cursorPath }

    // MARK: Keys

    /// Presses a key like a person: the window has it first, then the menu bar, then whoever has the keys.
    func press(_ keys: String..., file: StaticString = #filePath, line: UInt = #line) {
        for text in keys {
            guard let key = Key(text), let event = event(key) else {
                XCTFail("No such key: \(text)", file: file, line: line)
                continue
            }
            var target = window
            while let sheet = target.attachedSheet { target = sheet }
            if target.performKeyEquivalent(with: event) { continue }
            if let item = item(for: key, in: NSApplication.shared.mainMenu), let action = item.action,
                isPossible(item, in: target)
            {
                // The menu bar asks the active window, and a program that runs tests has none.
                if let target = item.target {
                    _ = target.perform(action, with: item)
                } else if let asked = target.firstResponder?.supplementalTarget(forAction: action, sender: item)
                    ?? target.firstResponder, (asked as AnyObject).responds(to: action)
                {
                    _ = (asked as AnyObject).perform(action, with: item)
                } else {
                    XCTFail("Nobody answers \(text)", file: file, line: line)
                }
                continue
            }
            target.firstResponder?.keyDown(with: event)
        }
    }

    private func isPossible(_ item: NSMenuItem, in window: NSWindow) -> Bool {
        // A terminal knows better than the files whether it has something to copy.
        if item.target == nil, let terminal = window.firstResponder as? TerminalView {
            return terminal.validateMenuItem(item)
        }
        if item.target == nil, let files = window.firstResponder as? ShelfTable {
            return files.validateUserInterfaceItem(item)
        }
        return (item as? CommandItem)?.validateMenuItem(item) != false
    }

    private func item(for key: Key, in menu: NSMenu?) -> NSMenuItem? {
        for item in menu?.items ?? [] {
            if let found = self.item(for: key, in: item.submenu) { return found }
            if !item.keyEquivalent.isEmpty, item.keyEquivalent == key.menuEquivalent,
                item.keyEquivalentModifierMask == key.modifiers
            {
                return item
            }
        }
        return nil
    }

    func type(_ text: String) { text.forEach { press($0 == " " ? "space" : String($0)) } }

    func event(_ key: Key) -> NSEvent? {
        let place = Key.places.first { $0.value == key.name }?.key ?? Self.letters[key.name]
        guard let place else { return nil }
        let characters: String =
            switch key.name {
            case "return": "\r"
            case "tab": key.modifiers.contains(.shift) ? "\u{19}" : "\t"
            case "space": " "
            case "delete": "\u{7f}"
            case "escape": "\u{1b}"
            default: key.menuEquivalent
            }
        let isShifted = key.modifiers.contains(.shift) && key.name.count == 1
        return NSEvent.keyEvent(
            with: .keyDown, location: .zero, modifierFlags: key.modifiers, timestamp: 0,
            windowNumber: window.windowNumber, context: nil,
            characters: isShifted ? characters.uppercased() : characters,
            charactersIgnoringModifiers: isShifted ? characters.uppercased() : characters,
            isARepeat: false, keyCode: place)
    }

    /// Where the letters are on an American keyboard, which the computers for tests have.
    private static let letters: [String: UInt16] = [
        "a": 0, "s": 1, "d": 2, "f": 3, "h": 4, "g": 5, "z": 6, "x": 7, "c": 8, "v": 9, "b": 11, "q": 12,
        "w": 13, "e": 14, "r": 15, "y": 16, "t": 17, "1": 18, "2": 19, "3": 20, "4": 21, "6": 22, "5": 23,
        "=": 24, "9": 25, "7": 26, "-": 27, "8": 28, "0": 29, "]": 30, "o": 31, "u": 32, "[": 33, "i": 34,
        "p": 35, "l": 37, "j": 38, "k": 40, ",": 43, "/": 44, "n": 45, "m": 46, ".": 47, "`": 50,
    ]
}
