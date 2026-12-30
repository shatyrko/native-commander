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

    /// What somebody has copied, if the program may look at it without a question of macOS.
    static var textWithoutAsking: String? {
        #if compiler(>=6.1)
            if #available(macOS 15.4, *) {
                let behavior = NSPasteboard.general.accessBehavior
                if behavior == .ask || behavior == .alwaysDeny { return nil }
            }
        #endif
        return NSPasteboard.general.string(forType: .string)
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

    /// A text or a picture that can become a file.
    struct Contents {
        var name = ""
        var data = Data()
        /// The data is a picture in a form that nobody wants as a file, and has to become a PNG first.
        var needsPNG = false
        /// A password manager has put it there.
        var isSecret = false
    }

    private static let secret = NSPasteboard.PasteboardType("org.nspasteboard.ConcealedType")
    /// The forms in which a picture is a file already, the best first.
    private static let pictures: [(type: NSPasteboard.PasteboardType, ending: String)] = [
        (.init("public.svg-image"), ".svg"), (.png, ".png"), (.init("public.jpeg"), ".jpg"),
        (.init("public.heic"), ".heic"), (.init("org.webmproject.webp"), ".webp"),
        (.init("com.compuserve.gif"), ".gif"),
    ]

    static var hasContents: Bool {
        NSPasteboard.general.availableType(from: [.string, .tiff] + pictures.map(\.type)) != nil
    }

    /// Nothing if there is nothing that could be a file.
    static func contents(of board: NSPasteboard = .general) -> Contents? {
        if board.availableType(from: [secret]) != nil { return Contents(isSecret: true) }
        // Programs for texts and tables add a picture of what was copied, but it is the text that counts.
        if let text = board.string(forType: .string),
            !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
        {
            return Contents(name: "Pasted text" + ending(of: text), data: Data(text.utf8))
        }
        for (type, ending) in pictures {
            if let data = board.data(forType: type), !data.isEmpty {
                return Contents(name: "Pasted picture" + ending, data: data)
            }
        }
        guard let data = board.data(forType: .tiff), !data.isEmpty else { return nil }
        return Contents(name: "Pasted picture.png", data: data, needsPNG: true)
    }

    /// The ending that tells other programs what the text is.
    static func ending(of text: String) -> String {
        let start = text.prefix(400).trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        if start.hasPrefix("<!doctype html") || start.hasPrefix("<html") { return ".html" }
        if start.hasPrefix("<svg") || (start.hasPrefix("<?xml") && start.contains("<svg")) { return ".svg" }
        if start.hasPrefix("<?xml") { return ".xml" }
        if start.hasPrefix("#!") { return start.contains("python") ? ".py" : ".sh" }
        if start.hasPrefix("{") || start.hasPrefix("["),
            (try? JSONSerialization.jsonObject(with: Data(text.utf8))) != nil
        {
            return ".json"
        }
        return ".txt"
    }

    nonisolated static func png(of picture: Data) -> Data? {
        NSBitmapImageRep(data: picture)?.representation(using: .png, properties: [:])
    }

    static func clear() { NSPasteboard.general.clearContents() }
}
