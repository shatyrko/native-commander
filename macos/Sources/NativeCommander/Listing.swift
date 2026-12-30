import CNativeCommander
import Foundation

/// One folder of the core, freed with this object.
///
/// The core allows a listing to move from one thread to another as long as only one uses it at a
/// time. That is how it is used here, although the compiler cannot check it: a listing is read in the
/// background, and from then on only the main thread knows it.
final class Listing: @unchecked Sendable {
    struct Failure: Error {
        enum Kind {
            case notFound, notPermitted, notAFolder, locked, stopped, other
        }

        let message: String
        var kind = Kind.other
    }

    struct Opened: Sendable {
        let result: Result<Listing, Failure>
        let milliseconds: Double
    }

    /// Nothing after the listing was given to another one.
    private var handle: OpaquePointer?
    /// The archive that this folder is, or in which it lies; empty for an ordinary folder.
    let archive: String

    /// Reads the folder on this thread, which may take long.
    init(path: String) throws {
        var error = NcError()
        let bytes = Array(path.utf8)
        guard let handle = nc_listing_open(bytes, bytes.count, 0, &error) else {
            let kind: Failure.Kind =
                switch error.code {
                case NC_ERROR_NOT_FOUND.rawValue: .notFound
                case NC_ERROR_PERMISSION_DENIED.rawValue: .notPermitted
                case NC_ERROR_NOT_A_FOLDER.rawValue: .notAFolder
                case NC_ERROR_LOCKED.rawValue: .locked
                case NC_ERROR_STOPPED.rawValue: .stopped
                // "Operation not permitted" is how macOS protects the folders of a person.
                default: error.os_code == EPERM ? .notPermitted : .other
                }
            throw Failure(message: error.text, kind: kind)
        }
        self.handle = handle
        archive = Archives.of(path)
    }

    /// What a search has found. The handle belongs to this object from now on.
    init?(taking handle: OpaquePointer?, archive: String) {
        guard let handle else { return nil }
        self.handle = handle
        self.archive = archive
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

    func entry(_ id: UInt32) -> FileRow? {
        var raw = NcRow()
        return nc_listing_entry(handle, id, &raw) ? FileRow(raw) : nil
    }

    /// Whether the entry lies in an archive, where it can be read but not changed. A search finds such
    /// entries next to ordinary ones.
    func isPacked(_ id: UInt32) -> Bool { nc_listing_is_packed(handle, id) }

    /// Whether a file can be read without unpacking all that is before it in its archive.
    func isQuick(_ id: UInt32) -> Bool {
        Archives.isQuick(archive.isEmpty ? Archives.named(in: "/" + path(of: id)) ?? "" : archive)
    }

    /// Puts what a counting knows by now into the sizes of the folders. Says whether something is new.
    func takeSizes(of digest: OpaquePointer) -> Bool { nc_listing_take_sizes(handle, digest) }

    func showHidden(_ shown: Bool) {
        nc_listing_show_hidden(handle, shown)
    }

    // MARK: Folders opened inside of the listing

    /// Shows the contents of a folder below its row.
    func openFolder(_ id: UInt32, contents: Listing) -> Bool {
        nc_listing_open_folder(handle, id, contents.giveAway())
    }

    /// Replaces the contents of an opened folder by what was read now.
    func refreshFolder(_ id: UInt32, contents: Listing) -> Bool {
        nc_listing_refresh_folder(handle, id, contents.giveAway())
    }

    func closeFolder(_ id: UInt32) {
        _ = nc_listing_close_folder(handle, id)
    }

    /// Outer ones first.
    var openedFolders: [UInt32] {
        ids { nc_listing_opened_folders(handle, $0, $1) }
    }

    /// Takes the order, the filter, the marks and the opened folders of the same folder as it was before.
    func takeOver(_ old: Listing) {
        nc_listing_take_over(handle, old.giveAway())
    }

    /// The opened folder in which an entry lies; nothing for an entry of the folder itself.
    func parent(of id: UInt32) -> UInt32? {
        var parent: UInt32 = 0
        return nc_listing_parent(handle, id, &parent) ? parent : nil
    }

    /// The path of an entry inside of the folder, for example "photos/2026/sea.jpg".
    func path(of id: UInt32) -> String {
        let bytes = nc_listing_path(handle, id)
        defer { nc_bytes_free(bytes) }
        return String(
            decoding: UnsafeBufferPointer(start: bytes.data, count: bytes.length), as: UTF8.self)
    }

    /// Finds an entry by that path.
    func find(_ path: String) -> UInt32? {
        let bytes = Array(path.utf8)
        var id: UInt32 = 0
        return nc_listing_find(handle, bytes, bytes.count, &id) ? id : nil
    }

    /// The next row, from `row` on and round the end, whose name starts with the text.
    func findStart(_ text: String, from row: Int) -> Int? {
        let bytes = Array(text.utf8)
        var found = 0
        return nc_listing_find_start(handle, bytes, bytes.count, max(0, row), &found) ? found : nil
    }

    // MARK: What a search has found

    /// Where an entry was found.
    struct Found {
        /// Its folder, seen from the one that was searched; empty for that one.
        let place: String
        /// The first line that fits, if somebody looked for text.
        let line: String?
        let lineNumber: Int
        /// How many lines fit; counting ends at 1000.
        let lineCount: Int
    }

    func found(_ id: UInt32) -> Found? {
        var raw = NcFound()
        guard nc_listing_found(handle, id, &raw) else { return nil }
        func text(_ start: UnsafePointer<UInt8>?, _ length: Int) -> String {
            String(decoding: UnsafeBufferPointer(start: start, count: length), as: UTF8.self)
        }
        return Found(
            place: text(raw.place, raw.place_length),
            line: raw.line.map { text($0, raw.line_length) }, lineNumber: Int(clamping: raw.line_number),
            lineCount: Int(clamping: raw.line_count))
    }

    // MARK: Marks. On macOS they are the selection of the table.

    struct Marks {
        let count: Int
        let bytes: UInt64
        /// How many of them lie in an archive.
        let packed: Int
    }

    var marks: Marks {
        let marks = nc_listing_marks(handle)
        return Marks(count: marks.count, bytes: marks.bytes, packed: marks.packed)
    }

    /// Exactly these rows, and nothing that the filter hides: a person works with what can be seen.
    func mark(only rows: IndexSet) {
        _ = nc_listing_mark_all(handle, NC_UNMARK_ALL.rawValue)
        for range in rows.rangeView {
            nc_listing_mark_rows(handle, range.lowerBound, range.upperBound - 1, true)
        }
    }

    /// The rows that are marked and shown.
    var markedRows: IndexSet {
        var rows = IndexSet()
        guard marks.count > 0 else { return rows }
        var raw = NcRow()
        for row in 0..<count where nc_listing_row(handle, row, &raw) && raw.marked {
            rows.insert(row)
        }
        return rows
    }

    /// The marked entries, without those inside of a marked folder.
    var chosen: [UInt32] {
        ids { nc_listing_chosen(handle, $0, $1) }
    }

    enum MarkAll {
        case all, none, opposite, again
    }

    func mark(_ id: UInt32, _ marked: Bool) {
        _ = nc_listing_mark(handle, id, marked)
    }

    func markAll(_ how: MarkAll) {
        let how =
            switch how {
            case .all: NC_MARK_ALL
            case .none: NC_UNMARK_ALL
            case .opposite: NC_MARK_OPPOSITE
            case .again: NC_MARK_AGAIN
            }
        _ = nc_listing_mark_all(handle, how.rawValue)
    }

    func markPattern(_ pattern: String, marked: Bool) {
        let bytes = Array(pattern.utf8)
        _ = nc_listing_mark_pattern(handle, bytes, bytes.count, false, marked)
    }

    func markSameExtension(as id: UInt32, marked: Bool) {
        _ = nc_listing_mark_same_extension(handle, id, marked)
    }

    /// Marks in each of the two what the other one does not have, or has in an older state.
    static func markDifferences(_ one: Listing, _ other: Listing) -> Int {
        nc_listing_mark_differences(one.handle, other.handle)
    }

    private func giveAway() -> OpaquePointer? {
        defer { handle = nil }
        return handle
    }

    private func ids(_ write: (UnsafeMutablePointer<UInt32>?, Int) -> Int) -> [UInt32] {
        let count = write(nil, 0)
        guard count > 0 else { return [] }
        var ids = [UInt32](repeating: 0, count: count)
        _ = write(&ids, count)
        return ids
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
    let isMarked: Bool
    /// A folder whose contents are shown below it.
    let isOpened: Bool
    /// 0 in the folder itself, 1 in a folder opened in it, ...
    let depth: Int
    let size: Int64?
    let modified: Date?

    /// A file that is on its way.
    init(expected: Operations.Expected) {
        id = .max
        name = expected.name
        kind = expected.isFolder ? .folder : .file
        isFolderLike = expected.isFolder
        isHidden = false
        isMarked = false
        isOpened = false
        depth = 0
        size = nil
        modified = nil
    }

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
        isMarked = raw.marked
        isOpened = raw.opened
        depth = Int(raw.depth)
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
        guard kind == .file || kind == .folder else { return nil }
        let ending = nameParts(name).ending
        return ending.isEmpty ? nil : ending.lowercased()
    }
}
