import CNativeCommander
import Foundation
import ImageIO

/// Is asked by the core again and again while it reads.
private func readingGoesOn(_ context: UnsafeMutableRawPointer?, _ done: Int, _ all: Int) -> Bool {
    guard let context else { return true }
    return Unmanaged<Archives.GoOn>.fromOpaque(context).takeUnretainedValue().goesOn
}

/// Documents of other programs as Markdown. The core reads Word, Excel, PowerPoint, OpenDocument, books, web
/// pages and tables; for printed pages see `Printed`.
enum Documents {
    enum Reading: UInt32 {
        case unknown
        /// Read in a moment.
        case document
        /// A PDF. If its pages are pictures, the letters have to be recognized.
        case printed
        /// Letters in it can be recognized.
        case picture
    }

    /// How a file with this name would be read. Does not ask the disk.
    static func reading(of path: String) -> Reading {
        let bytes = Array(path.utf8)
        let reading = Reading(rawValue: nc_document_reading(bytes, bytes.count)) ?? .unknown
        // macOS can open more pictures than the programs that the core uses.
        let ending = (path as NSString).pathExtension.lowercased()
        return reading == .unknown && ["heic", "heif", "avif"].contains(ending) ? .picture : reading
    }

    struct Failure: Error {
        let code: UInt32
        let message: String

        init(code: UInt32, message: String) { (self.code, self.message) = (code, message) }
        init(_ error: NcError) { (code, message) = (error.code, error.text) }
        init(_ code: NcErrorCode) { (self.code, message) = (code.rawValue, "") }

        var isStopped: Bool { code == NC_ERROR_STOPPED.rawValue }

        /// For people.
        var text: String {
            switch code {
            case NC_ERROR_LOCKED.rawValue: "It is protected by a password."
            case NC_ERROR_DAMAGED.rawValue: "It is damaged, or it is something else than its name says."
            case NC_ERROR_TOO_LARGE.rawValue: "It is too large."
            case NC_ERROR_NO_TEXT.rawValue: "There is no text in it."
            case NC_ERROR_NOT_TEXT.rawValue: "This kind of file cannot be read as a text."
            default: message
            }
        }
    }

    /// It never changes after it was read.
    final class Document: @unchecked Sendable {
        private let raw: OpaquePointer

        fileprivate init(_ raw: OpaquePointer) { self.raw = raw }
        deinit { nc_document_free(raw) }

        /// One out of a text that is Markdown already.
        init?(text: String) {
            let bytes = Array(text.utf8)
            guard let raw = nc_document_from_text(bytes, bytes.count) else { return nil }
            self.raw = raw
        }

        var markdown: String {
            var length = 0
            guard let text = nc_document_markdown(raw, &length) else { return "" }
            return String(decoding: UnsafeBufferPointer(start: text, count: length), as: UTF8.self)
        }

        /// By the names that stand in the text.
        var pictures: [String: Data] {
            var all: [String: Data] = [:]
            for index in 0..<nc_document_picture_count(raw) {
                var name: UnsafePointer<UInt8>?
                var (nameLength, length) = (0, 0)
                let data = nc_document_picture(raw, index, &name, &nameLength, &length)
                guard let data else { continue }
                let bytes = UnsafeBufferPointer(start: name, count: nameLength)
                all[String(decoding: bytes, as: UTF8.self)] = Data(bytes: data, count: length)
            }
            return all
        }

        /// Writes it into a folder as "name.md", without replacing anything. Gives back the path, and the one of
        /// the folder with the pictures if there are any.
        func save(in folder: String, as name: String) throws(Failure) -> [String] {
            let (folder, name) = (Array(folder.utf8), Array(name.utf8))
            var error = NcError()
            let saved = Documents.list(
                nc_document_save(raw, folder, folder.count, name, name.count, &error))
            guard !saved.isEmpty else { throw Failure(error) }
            return saved
        }
    }

    /// Bytes. A longer text is not for the clipboard, and hardly a note.
    private static let longestText: UInt64 = 16 << 20
    /// Bytes of a file in an archive.
    private static let mostUnpacked: UInt64 = 512 << 20

    /// Takes long. `whole` is for somebody who wants everything, and not only a look; only then letters in
    /// pictures are recognized.
    static func read(
        _ path: String, whole: Bool = true, _ goOn: Archives.GoOn = .init(),
        _ tell: FileWork.Tell = { _, _ in }
    ) throws(Failure) -> Document {
        var place = path
        if Archives.isInside(path) {
            do {
                place = try Archives.takeOut(path, atMost: mostUnpacked, goOn)
            } catch let failure as Archives.Failure {
                throw Failure(code: failure.code, message: failure.message)
            } catch {
                throw Failure(NC_ERROR_OTHER)
            }
        }
        switch reading(of: path) {
        case .document: return try readDocument(place, whole: whole, goOn)
        case .printed: return try Printed.read(place, whole: whole, goOn, tell)
        case .picture: return try Printed.readPicture(place)
        case .unknown: return try readText(place)
        }
    }

    /// Only as much as somebody looks at. It has to be a document of another program.
    static func readForLook(_ path: String, _ goOn: Archives.GoOn) throws(Failure) -> Document {
        try readDocument(path, whole: false, goOn)
    }

    private static func readDocument(_ path: String, whole: Bool, _ goOn: Archives.GoOn) throws(Failure)
        -> Document
    {
        let bytes = Array(path.utf8)
        var (wish, error) = (NcReadWish(), NcError())
        wish.whole = whole
        wish.go_on = readingGoesOn
        wish.context = Unmanaged.passUnretained(goOn).toOpaque()
        let raw = withExtendedLifetime(goOn) { nc_document_read(bytes, bytes.count, &wish, &error) }
        guard let raw else { throw Failure(error) }
        return Document(raw)
    }

    private static func readText(_ path: String) throws(Failure) -> Document {
        let bytes = Array(path.utf8)
        var (text, error) = (NcBytes(), NcError())
        guard let file = nc_text_open(bytes, bytes.count, longestText, &text, &error) else {
            throw Failure(error)
        }
        nc_text_free(file)
        defer { nc_bytes_free(text) }
        guard let raw = nc_document_from_text(text.data, text.length) else { throw Failure(NC_ERROR_OTHER) }
        return Document(raw)
    }

    /// Makes a document out of the letters on pages.
    static func document(of pages: [Printed.Sheet]) throws(Failure) -> Document {
        guard let all = nc_pages_new() else { throw Failure(NC_ERROR_OTHER) }
        for page in pages {
            let texts = page.pieces.flatMap { [$0.text, $0.link] }
            Archives.withTexts(texts) { texts in
                let raw = page.pieces.enumerated().map { index, piece in
                    let (text, link) = (texts[index * 2], texts[index * 2 + 1])
                    return NcPiece(
                        text: text.bytes, text_length: text.length, link: link.bytes,
                        link_length: link.length, left: Float(piece.box.minX), top: Float(piece.box.minY),
                        width: Float(piece.box.width), height: Float(piece.box.height),
                        size: Float(piece.size), look: piece.look)
                }
                nc_pages_add(all, Float(page.height), raw, raw.count)
            }
        }
        guard let raw = nc_pages_end(all) else { throw Failure(NC_ERROR_OTHER) }
        return Document(raw)
    }

    /// The folders with notes of Obsidian, from the list that it keeps; the one used last comes first.
    static func vaults(in list: String) -> [String] {
        let bytes = Array(list.utf8)
        return Self.list(nc_obsidian_vaults(bytes, bytes.count)).filter {
            var isFolder: ObjCBool = false
            return FileManager.default.fileExists(atPath: $0, isDirectory: &isFolder) && isFolder.boolValue
        }
    }

    static let listOfVaults =
        NSHomeDirectory() + "/Library/Application Support/obsidian/obsidian.json"

    /// Every entry ends with a zero.
    private static func list(_ bytes: NcBytes) -> [String] {
        defer { nc_bytes_free(bytes) }
        guard let data = bytes.data else { return [] }
        let text = String(decoding: UnsafeBufferPointer(start: data, count: bytes.length), as: UTF8.self)
        return text.split(separator: "\0").map(String.init)
    }
}
