import CNativeCommander
import Foundation
import UniformTypeIdentifiers

/// A text file that somebody changes in the window. Reading and writing take as long as the disk, and every
/// thread may do that; one waits for the other.
final class TextFile: @unchecked Sendable {
    struct Problem: Error, Sendable {
        let code: UInt32
        let message: String

        /// Somebody else has written something into the file.
        var isChanged: Bool { code == NC_ERROR_CHANGED.rawValue }
        var isGone: Bool { code == NC_ERROR_NOT_FOUND.rawValue }
    }

    /// Bytes. The window has the whole text in it.
    private static let longest: UInt64 = 2 << 20
    /// A longer line would take seconds to lay out, after every key.
    private static let longestLine = 20_000

    private let core: OpaquePointer
    private let lock = NSLock()

    private init(_ core: OpaquePointer) { self.core = core }
    deinit { nc_text_free(core) }

    static func open(_ path: String) throws(Problem) -> (file: TextFile, text: String) {
        var error = NcError()
        var raw = NcBytes()
        let name = Array(path.utf8)
        guard let core = nc_text_open(name, name.count, longest, &raw, &error) else {
            switch error.code {
            case NC_ERROR_TOO_LARGE.rawValue:
                throw Problem(code: error.code, message: "This text is too long to be changed here.")
            case NC_ERROR_NOT_TEXT.rawValue:
                throw Problem(
                    code: error.code, message: "This text is not written in UTF-8, so it cannot be changed here.")
            default: throw Problem(code: error.code, message: message(of: error))
            }
        }
        let file = TextFile(core)
        defer { nc_bytes_free(raw) }
        let bytes = UnsafeBufferPointer(start: raw.data, count: raw.length)
        let newLine = UInt8(ascii: "\n")
        if bytes.split(separator: newLine).contains(where: { $0.count > longestLine }) {
            throw Problem(code: 0, message: "A line of this text is too long to be changed here.")
        }
        return (file, String(decoding: bytes, as: UTF8.self))
    }

    /// Nothing if the whole text is safe on the disk now.
    func save(_ text: String, anyway: Bool) -> Problem? {
        var error = NcError()
        let bytes = Array(text.utf8)
        lock.lock()
        defer { lock.unlock() }
        if nc_text_save(core, bytes, bytes.count, anyway, &error) { return nil }
        return Problem(code: error.code, message: message(of: error))
    }

    /// Whether somebody else may have changed the file.
    var isOutdated: Bool {
        lock.lock()
        defer { lock.unlock() }
        return nc_text_is_outdated(core)
    }

    /// By its name. A file of a kind that nobody knows may be one, too.
    static func mayBeText(_ path: String) -> Bool {
        let name = nameOf(path)
        if CodeReader.language(of: name, "") != nil { return true }
        let ending = nameParts(name).ending
        guard !ending.isEmpty, let type = UTType(filenameExtension: ending) else { return true }
        if type.conforms(to: .rtf) || type.conforms(to: .flatRTFD) { return false }
        return type.isDynamic || type.conforms(to: .text)
    }
}
