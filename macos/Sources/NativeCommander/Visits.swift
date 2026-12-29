import CNativeCommander
import Foundation

/// The folders a person goes to, so that a few letters are enough to find one again.
@MainActor
final class Visits {
    /// Only the main thread uses it, and at the end nobody.
    private nonisolated(unsafe) let handle: OpaquePointer?

    init(file: String) {
        let bytes = Array(file.utf8)
        handle = nc_visits_open(bytes, bytes.count)
    }

    deinit {
        nc_visits_free(handle)
    }

    func add(_ folder: String) {
        let bytes = Array(folder.utf8)
        nc_visits_add(handle, bytes, bytes.count, now)
    }

    func forget(_ folder: String) {
        let bytes = Array(folder.utf8)
        nc_visits_forget(handle, bytes, bytes.count)
    }

    /// The best ones for a text, the best one first.
    func search(_ text: String, most: Int) -> [String] {
        let bytes = Array(text.utf8)
        let found = nc_visits_search(handle, bytes, bytes.count, now, most)
        defer { nc_bytes_free(found) }
        return UnsafeBufferPointer(start: found.data, count: found.length)
            .split(separator: 0).map { String(decoding: $0, as: UTF8.self) }
    }

    func save() {
        _ = nc_visits_save(handle)
    }

    private var now: UInt64 { UInt64(max(0, Date().timeIntervalSince1970)) }
}
