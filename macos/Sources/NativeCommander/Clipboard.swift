import AppKit

/// Files on the clipboard, as the Finder and everybody else puts them there. macOS knows no cut files, so
/// this program remembers by itself that the ones it has put there are to be moved.
@MainActor
enum Clipboard {
    private static var cutCount = -1

    static func put(_ paths: [String], cut: Bool) {
        let board = NSPasteboard.general
        board.clearContents()
        board.writeObjects(paths.map { URL(fileURLWithPath: $0) as NSURL })
        cutCount = cut ? board.changeCount : -1
    }

    static func put(text: String) {
        let board = NSPasteboard.general
        board.clearContents()
        board.setString(text, forType: .string)
    }

    static var hasFiles: Bool {
        NSPasteboard.general.canReadObject(
            forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true])
    }

    static var paths: [String] {
        let urls = NSPasteboard.general.readObjects(
            forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true])
        return (urls as? [URL] ?? []).map(Paths.of)
    }

    /// Whether what is there now was cut here. It ends when another program puts something there.
    static var isCut: Bool { NSPasteboard.general.changeCount == cutCount }

    static func clear() { NSPasteboard.general.clearContents() }
}
