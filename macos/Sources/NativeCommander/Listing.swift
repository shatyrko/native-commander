import CNativeCommander
import Foundation

/// One folder of the core, freed with this object.
///
/// The core allows a listing to move from one thread to another as long as only one uses it at a
/// time. That is how it is used here, although the compiler cannot check it: a listing is read in the
/// background, and from then on only the main thread knows it.
final class Listing: @unchecked Sendable {
    struct Failure: Error {
        let message: String
    }

    struct Opened: Sendable {
        let result: Result<Listing, Failure>
        let milliseconds: Double
    }

    private let handle: OpaquePointer

    /// Reads the folder on this thread, which may take long.
    init(path: String) throws {
        var error = NcError()
        let bytes = Array(path.utf8)
        guard let handle = nc_listing_open(bytes, bytes.count, 0, &error) else {
            let message = withUnsafeBytes(of: error.message) { bytes in
                String(decoding: bytes.prefix { $0 != 0 }, as: UTF8.self)
            }
            throw Failure(message: message)
        }
        self.handle = handle
    }

    deinit {
        nc_listing_free(handle)
    }

    /// Reads the folder in the background. The threads of Swift tasks must not wait for a slow disk,
    /// so this uses a queue that is made for waiting.
    static func open(path: String) async -> Opened {
        await withCheckedContinuation { continuation in
            DispatchQueue.global(qos: .userInitiated).async {
                let stopwatch = Stopwatch()
                let result: Result<Listing, Failure>
                do {
                    result = .success(try Listing(path: path))
                } catch {
                    result = .failure(error as? Failure ?? Failure(message: "\(error)"))
                }
                continuation.resume(
                    returning: Opened(result: result, milliseconds: stopwatch.milliseconds))
            }
        }
    }

    func sort(by key: NcSortKey, ascending: Bool) {
        _ = nc_listing_sort(
            handle, key.rawValue, (ascending ? NC_ASCENDING : NC_DESCENDING).rawValue)
    }

    func filter(_ text: String) {
        let bytes = Array(text.utf8)
        _ = nc_listing_filter(handle, bytes, bytes.count)
    }

    /// The number of rows that are shown.
    var count: Int { nc_listing_count(handle) }
    var total: Int { nc_listing_total(handle) }
    var totalFolders: Int { nc_listing_total_folders(handle) }
    var isComplete: Bool { nc_listing_is_complete(handle) }

    subscript(row: Int) -> FileRow? {
        var raw = NcRow()
        guard row >= 0, nc_listing_row(handle, row, &raw) else { return nil }
        return FileRow(raw)
    }

    func row(ofID id: UInt32) -> Int? {
        var row = 0
        return nc_listing_row_of_id(handle, id, &row) ? row : nil
    }
}

/// One row, copied out of the core because it is about to be drawn.
struct FileRow {
    enum Kind {
        case folder, file, link, brokenLink, other
    }

    let id: UInt32
    let name: String
    let kind: Kind
    /// A folder, or a link to one.
    let isFolderLike: Bool
    let isHidden: Bool
    let size: Int64?
    let modified: Date?

    init(_ raw: NcRow) {
        id = raw.id
        name = String(
            decoding: UnsafeBufferPointer(start: raw.display_name, count: raw.display_name_length),
            as: UTF8.self)
        let isBroken = UInt32(raw.target) == NC_TARGET_BROKEN.rawValue
        switch UInt32(raw.kind) {
        case NC_KIND_FOLDER.rawValue: kind = .folder
        case NC_KIND_FILE.rawValue: kind = .file
        case NC_KIND_SYMLINK.rawValue: kind = isBroken ? .brokenLink : .link
        default: kind = .other
        }
        isFolderLike = kind == .folder || UInt32(raw.target) == NC_TARGET_FOLDER.rawValue
        isHidden = raw.hidden
        size = raw.has_size ? Int64(clamping: raw.size) : nil
        modified =
            raw.has_modified
            ? Date(
                timeIntervalSince1970: Double(raw.modified_seconds) + Double(raw.modified_nanos)
                    / 1e9)
            : nil
    }

    /// The part after the last dot, in small letters. A leading dot does not start an extension.
    var fileExtension: String? {
        guard kind == .file, let dot = name.lastIndex(of: "."), dot > name.startIndex else {
            return nil
        }
        let text = name[name.index(after: dot)...]
        return text.isEmpty ? nil : text.lowercased()
    }
}
