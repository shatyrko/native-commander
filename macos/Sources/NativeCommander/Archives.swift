import CNativeCommander
import Foundation
import os

/// Asked by the core again and again during a long call.
private func goesOn(_ context: UnsafeMutableRawPointer?) -> Bool {
    context.map { Unmanaged<Archives.GoOn>.fromOpaque($0).takeUnretainedValue().goesOn } ?? true
}

/// Archives as the core sees them: files that open like folders. Nothing can be changed in there, and a
/// single file has to be taken out before anybody can read it.
enum Archives {
    /// Whether a file with this name opens like a folder. Does not ask the disk.
    static func isName(_ name: String) -> Bool {
        let bytes = Array(name.utf8)
        return nc_archive_is_name(bytes, bytes.count)
    }

    /// Documents and programs that are archives inside. They open like a folder only when a person asks
    /// for it.
    static func mayBeArchive(_ name: String) -> Bool {
        insides.contains((name as NSString).pathExtension.lowercased())
    }

    private static let insides: Set<String> = [
        "apk", "appx", "cbz", "cbr", "deb", "docx", "epub", "exe", "ipa", "iso", "jar", "key", "kra",
        "numbers", "odp", "ods", "odt", "ora", "pages", "pkg", "pptx", "rpm", "vsix", "war", "whl", "xar",
        "xlsx", "xpi",
    ]

    /// The archive that this path leads into, or to; empty for an ordinary folder. Asks the disk.
    static func of(_ path: String) -> String {
        let bytes = Array(path.utf8)
        return text(nc_archive_of(bytes, bytes.count)) ?? ""
    }

    /// Whether `path` is something in this archive. An empty archive contains nothing.
    static func contains(_ archive: String, _ path: String) -> Bool {
        !archive.isEmpty && inside(of: archive, path) != nil
    }

    /// Whether the path leads to something in an archive. Asks the disk.
    static func isInside(_ path: String) -> Bool { contains(of(path), path) }

    /// The folder on the way to this path that has the name of an archive. Does not ask the disk.
    static func named(in path: String) -> String? {
        var way = parentOf(path)
        while way != "/" {
            if isName(nameOf(way)) || mayBeArchive(nameOf(way)) { return way }
            way = parentOf(way)
        }
        return nil
    }

    /// Whether this folder is an archive or in one, where nothing can be put. Asks the disk only if a name
    /// looks like it.
    static func isFull(_ folder: String) -> Bool {
        (isName(nameOf(folder)) || named(in: folder) != nil) && !of(folder).isEmpty
    }

    /// Whether one file can be read without unpacking all that is before it.
    static func isQuick(_ archive: String) -> Bool {
        ["zip", "cbz"].contains((archive as NSString).pathExtension.lowercased())
    }

    /// How far the reading of an archive that is being opened has come, from 0 to 1.
    static func progress(_ path: String) -> Double? {
        let bytes = Array(path.utf8)
        var (done, all): (UInt64, UInt64) = (0, 0)
        guard nc_archive_progress(bytes, bytes.count, &done, &all), all > 0 else { return nil }
        return Double(done) / Double(all)
    }

    /// Nobody wants to see it any more.
    static func stopReading(_ path: String) {
        let bytes = Array(path.utf8)
        nc_archive_stop_listing(bytes, bytes.count)
    }

    /// Tries a password in the background. Nothing if it fits, and otherwise the reason.
    static func unlock(_ path: String, with password: String) async -> String? {
        await withCheckedContinuation { continuation in
            DispatchQueue.global(qos: .userInitiated).async {
                let (path, key) = (Array(path.utf8), Array(password.utf8))
                var error = NcError()
                let fits = nc_archive_unlock(path, path.count, key, key.count, &error)
                continuation.resume(returning: fits ? nil : error.text)
            }
        }
    }

    // MARK: Taking files out

    struct Failure: Error {
        let code: UInt32
        let message: String

        var isLocked: Bool { code == NC_ERROR_LOCKED.rawValue }
        var isTooLarge: Bool { code == NC_ERROR_TOO_LARGE.rawValue }
        var isStopped: Bool { code == NC_ERROR_STOPPED.rawValue }
    }

    /// To give up something that takes long.
    final class GoOn: Sendable {
        private let isOn = OSAllocatedUnfairLock(initialState: true)
        private let end: Date?

        init(atMost seconds: Double? = nil) { end = seconds.map { Date(timeIntervalSinceNow: $0) } }

        func stop() { isOn.withLock { $0 = false } }
        var goesOn: Bool { isOn.withLock { $0 } && end.map { $0 > Date() } ?? true }
    }

    /// A copy of one file, which cannot be written to. It stays until the program ends. This may take long.
    static func takeOut(_ path: String, atMost largest: UInt64, _ goOn: GoOn = GoOn()) throws -> String {
        try take(path, into: copies.folder, largest, goOn)
    }

    /// The same, but the copy belongs to the caller, who deletes it.
    static func takeOutForMyself(_ path: String, atMost largest: UInt64, _ goOn: GoOn = GoOn()) throws
        -> String
    {
        // Apart from the others, so that nobody else is looking at it when it is deleted.
        try take(path, into: joined(copies.folder, "own"), largest, goOn)
    }

    private static func take(_ path: String, into folder: String, _ largest: UInt64, _ goOn: GoOn) throws
        -> String
    {
        let (path, folder) = (Array(path.utf8), Array(folder.utf8))
        var error = NcError()
        let file = withExtendedLifetime(goOn) {
            nc_archive_take_out(
                path, path.count, folder, folder.count, largest, goesOn,
                Unmanaged.passUnretained(goOn).toOpaque(), &error)
        }
        guard let taken = text(file) else { throw Failure(code: error.code, message: error.text) }
        return taken
    }

    /// Where `giveOut` puts copies for other programs. Ordinary files need none and keep their paths.
    static func placesOutside(_ paths: [String]) -> [String] {
        let folder = Array(joined(copies.folder, "given").utf8)
        let places = withTexts(paths) {
            text(nc_archive_places_outside($0.baseAddress, $0.count, folder, folder.count))
        }
        return places?.split(separator: "\0", omittingEmptySubsequences: false).map(String.init) ?? []
    }

    /// Files and folders out of one or several archives, complete or not at all. This may take long.
    static func giveOut(_ paths: [String], atMost largest: UInt64, _ goOn: GoOn = GoOn()) throws {
        let folder = Array(joined(copies.folder, "given").utf8)
        var error = NcError()
        let done = withTexts(paths) { texts in
            withExtendedLifetime(goOn) {
                nc_archive_give_out(
                    texts.baseAddress, texts.count, folder, folder.count, largest, goesOn,
                    Unmanaged.passUnretained(goOn).toOpaque(), &error)
            }
        }
        if !done { throw Failure(code: error.code, message: error.text) }
    }

    static func withTexts<T>(_ texts: [String], _ body: (UnsafeBufferPointer<NcText>) -> T) -> T {
        let parts = texts.map { Array($0.utf8) }
        return parts.flatMap { $0 }.withUnsafeBufferPointer { all in
            var (list, start): ([NcText], Int) = ([], 0)
            for part in parts {
                list.append(NcText(bytes: all.baseAddress.map { $0 + start }, length: part.count))
                start += part.count
            }
            return list.withUnsafeBufferPointer(body)
        }
    }

    private static func text(_ bytes: NcBytes) -> String? {
        defer { nc_bytes_free(bytes) }
        guard let data = bytes.data else { return nil }
        return String(decoding: UnsafeBufferPointer(start: data, count: bytes.length), as: UTF8.self)
    }

    // MARK: The folder for the copies

    /// For something else that only this program needs, and only until it ends.
    static var folderOfCopies: String { copies.folder }

    private static let copies = Copies()

    /// `folder` belongs to all windows of the program. Copies that a program has left there that did not end
    /// well go away.
    static func keepCopies(in folder: String) {
        copies.use(folder)
        DispatchQueue.global(qos: .utility).async { copies.removeOldOnes() }
    }

    /// Those that were given to another program may still be open there, so they stay until the next start.
    static func leaveCopies() { copies.leave() }
    static func removeCopies() { copies.end() }

    /// As long as this program runs, it holds a lock on its folder, so that another one does not take it for
    /// an old one.
    private final class Copies: Sendable {
        private struct State {
            var all = NSTemporaryDirectory() + "native-commander"
            var folder = ""
            var handle: Int32 = -1
            var isKept = false
        }
        private let state = OSAllocatedUnfairLock(initialState: State())

        func use(_ all: String) {
            end()
            state.withLock { $0.all = all }
        }

        var folder: String {
            state.withLock { state in
                if !state.folder.isEmpty { return state.folder }
                let folder = joined(state.all, "\(getpid())")
                try? FileManager.default.createDirectory(
                    atPath: folder, withIntermediateDirectories: true,
                    attributes: [.posixPermissions: 0o700])
                chmod(state.all, 0o700)
                state.handle = open(folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC)
                if state.handle >= 0 { flock(state.handle, LOCK_SH | LOCK_NB) }
                state.folder = folder
                return folder
            }
        }

        func leave() { state.withLock { $0.isKept = true } }

        func end() {
            let old = state.withLock { state in
                defer { state = State(all: state.all) }
                return state
            }
            if !old.folder.isEmpty, !old.isKept { try? FileManager.default.removeItem(atPath: old.folder) }
            if old.handle >= 0 { close(old.handle) }
        }

        func removeOldOnes() {
            let all = state.withLock { $0.all }
            for name in (try? FileManager.default.contentsOfDirectory(atPath: all)) ?? [] {
                let folder = joined(all, name)
                let handle = open(folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC)
                guard handle >= 0 else { continue }
                if flock(handle, LOCK_EX | LOCK_NB) == 0 {
                    try? FileManager.default.removeItem(atPath: folder)
                }
                close(handle)
            }
        }
    }
}
