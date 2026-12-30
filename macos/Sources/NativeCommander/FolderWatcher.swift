import CoreServices
import Foundation

/// Tells when something changed in one of a few folders. macOS reports everything below a folder, so what
/// happens deeper is thrown away here.
@MainActor
final class FolderWatcher {
    var onChange: (String) -> Void = { _ in }

    private nonisolated(unsafe) var stream: FSEventStreamRef?
    /// The folders by the path that macOS uses for them, which is without links.
    private var folders: [String: String] = [:]
    /// Single files such as an archive, and how they looked last, by the folder that they are in.
    private var files: [String: [String: Look]] = [:]
    private var watched: (folders: Set<String>, files: Set<String>) = ([], [])

    private struct Look: Equatable {
        var number: UInt64 = 0
        var size: Int64 = 0
        var seconds = 0
        var nanos = 0

        init(_ path: String) {
            var about = stat()
            guard stat(path, &about) == 0 else { return }
            (number, size) = (about.st_ino, about.st_size)
            (seconds, nanos) = (about.st_mtimespec.tv_sec, about.st_mtimespec.tv_nsec)
        }
    }

    deinit {
        Self.end(stream)
    }

    func watch(_ paths: Set<String>, files single: Set<String> = []) {
        guard watched != (paths, single) else { return }
        stop()
        watched = (paths, single)
        folders = Dictionary(paths.map { (Self.realPath($0), $0) }, uniquingKeysWith: { a, _ in a })
        for file in single { files[Self.realPath(parentOf(file)), default: [:]][file] = Look(file) }
        guard !folders.isEmpty || !files.isEmpty else { return }

        var context = FSEventStreamContext()
        context.info = Unmanaged.passUnretained(self).toOpaque()
        let callback: FSEventStreamCallback = { _, info, count, paths, flags, _ in
            guard let info else { return }
            let watcher = Unmanaged<FolderWatcher>.fromOpaque(info).takeUnretainedValue()
            let paths = unsafeBitCast(paths, to: NSArray.self)
            let everything = UInt32(
                kFSEventStreamEventFlagMustScanSubDirs | kFSEventStreamEventFlagRootChanged)
            var changed: Set<String> = []
            var isEverything = false
            for index in 0..<count {
                if let path = paths[index] as? String { changed.insert(path) }
                isEverything = isEverything || flags[index] & everything != 0
            }
            let (found, all) = (changed, isEverything)
            // The stream runs on the main queue.
            MainActor.assumeIsolated {
                watcher.changed(found, everything: all)
            }
        }
        stream = FSEventStreamCreate(
            nil, callback, &context, Array(Set(folders.keys).union(files.keys)) as CFArray,
            FSEventStreamEventId(kFSEventStreamEventIdSinceNow), 0.2,
            FSEventStreamCreateFlags(
                kFSEventStreamCreateFlagUseCFTypes | kFSEventStreamCreateFlagNoDefer
                    | kFSEventStreamCreateFlagWatchRoot))
        guard let stream else { return }
        FSEventStreamSetDispatchQueue(stream, .main)
        FSEventStreamStart(stream)
    }

    func stop() {
        (folders, files, watched) = ([:], [:], ([], []))
        Self.end(stream)
        stream = nil
    }

    private nonisolated static func end(_ stream: FSEventStreamRef?) {
        guard let stream else { return }
        FSEventStreamStop(stream)
        FSEventStreamInvalidate(stream)
        FSEventStreamRelease(stream)
    }

    private func changed(_ paths: Set<String>, everything: Bool) {
        let paths = Set(paths.map { $0.count > 1 && $0.hasSuffix("/") ? String($0.dropLast()) : $0 })
        var found = Set(everything ? Array(folders.values) : paths.compactMap { folders[$0] })
        for (folder, known) in files where everything || paths.contains(folder) {
            for (file, before) in known {
                let now = Look(file)
                guard now != before else { continue }
                files[folder]?[file] = now
                found.insert(file)
            }
        }
        found.forEach(onChange)
    }

    private static func realPath(_ path: String) -> String {
        guard let real = realpath(path, nil) else { return path }
        defer { free(real) }
        return String(cString: real)
    }
}
