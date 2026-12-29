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

    deinit {
        Self.end(stream)
    }

    func watch(_ paths: Set<String>) {
        guard paths != Set(folders.values) else { return }
        stop()
        folders = Dictionary(paths.map { (Self.realPath($0), $0) }, uniquingKeysWith: { a, _ in a })
        guard !folders.isEmpty else { return }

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
            nil, callback, &context, Array(folders.keys) as CFArray,
            FSEventStreamEventId(kFSEventStreamEventIdSinceNow), 0.2,
            FSEventStreamCreateFlags(
                kFSEventStreamCreateFlagUseCFTypes | kFSEventStreamCreateFlagNoDefer
                    | kFSEventStreamCreateFlagWatchRoot))
        guard let stream else { return }
        FSEventStreamSetDispatchQueue(stream, .main)
        FSEventStreamStart(stream)
    }

    func stop() {
        folders = [:]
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
        let found =
            everything
            ? Set(folders.values)
            : Set(
                paths.compactMap { path in
                    folders[path.count > 1 && path.hasSuffix("/") ? String(path.dropLast()) : path]
                })
        found.forEach(onChange)
    }

    private static func realPath(_ path: String) -> String {
        guard let real = realpath(path, nil) else { return path }
        defer { free(real) }
        return String(cString: real)
    }
}
