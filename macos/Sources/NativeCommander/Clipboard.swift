import AppKit

/// Files on the clipboard, as the Finder and everybody else puts them there. macOS knows no cut files, so
/// this program remembers by itself that the ones it has put there are to be moved.
@MainActor
enum Clipboard {
    private static var cutCount = -1
    /// Unpacks what is on the clipboard when another program wants it.
    private static var unpacker: PackedOnClipboard?

    /// `packed`: those of them that are in an archive.
    static func put(_ paths: [String], packed: Set<String> = [], cut: Bool) {
        let board = NSPasteboard.general
        board.clearContents()
        unpacker = packed.isEmpty ? nil : PackedOnClipboard(paths.filter(packed.contains))
        let ordinary = paths.filter { !packed.contains($0) }.map { URL(fileURLWithPath: $0) as NSURL }
        board.writeObjects(ordinary + (unpacker?.items() ?? []))
        cutCount = cut ? board.changeCount : -1
    }

    static func put(text: String) {
        let board = NSPasteboard.general
        board.clearContents()
        board.setString(text, forType: .string)
    }

    static var hasFiles: Bool {
        hasPacked
            || NSPasteboard.general.canReadObject(
                forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true])
    }

    static var paths: [String] { FilesOutside.paths(on: .general) }

    /// Whether some of them are in an archive, out of which nothing can be moved.
    static var hasPacked: Bool { FilesOutside.arePacked(on: .general) }

    /// Whether what is there now was cut here. It ends when another program puts something there.
    static var isCut: Bool { NSPasteboard.general.changeCount == cutCount }

    static func clear() { NSPasteboard.general.clearContents() }
}
