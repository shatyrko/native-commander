import CNativeCommander
import Foundation
import Observation

/// Counts what is in a folder and in everything below it. The threads of the core do that; this says on the
/// main thread what is new. Whoever lets go of it ends the counting.
@MainActor
@Observable
final class FolderDigest {
    /// Whether to count everywhere, or not in a folder that comes over a network: there it costs much, and
    /// somebody should have asked for it.
    enum Reach { case everywhere, notFar }

    struct Facts: Sendable {
        var files: UInt64 = 0
        var bytes: UInt64 = 0
        var folders: UInt64 = 0
        var isRunning = true
    }

    let folder: String
    /// Nothing until something was counted.
    private(set) var facts: Facts?
    /// The folder is on a network, and nobody asked to count there.
    private(set) var isLeftOut = false
    private(set) var isDone = false
    @ObservationIgnored private var work: Task<Void, Never>?

    private final class Handle: @unchecked Sendable {
        let raw: OpaquePointer

        init?(_ folder: String) {
            var error = NcError()
            let bytes = Array(folder.utf8)
            guard let raw = nc_digest_start(bytes, bytes.count, &error) else { return nil }
            self.raw = raw
        }

        deinit { nc_digest_free(raw) }

        var facts: Facts? {
            guard let view = nc_digest_view(raw, 0) else { return nil }
            defer { nc_digest_view_free(view) }
            let (total, folders, running) = (view.pointee.total, view.pointee.folders, view.pointee.running)
            return Facts(files: total.files, bytes: total.bytes, folders: folders, isRunning: running)
        }
    }

    private struct Begun: Sendable {
        var handle: Handle?
        var isLeftOut = false
    }

    init(_ folder: String, _ reach: Reach) {
        self.folder = folder
        work = Task { [weak self] in
            let begun = await Self.begin(folder, reach)
            self?.isLeftOut = begun.isLeftOut
            while !Task.isCancelled, let facts = begun.handle?.facts {
                self?.facts = facts
                guard facts.isRunning, self != nil else { break }
                try? await Task.sleep(for: .milliseconds(60))
            }
            self?.isDone = true
        }
    }

    deinit { work?.cancel() }

    /// The first look at a folder may take long, for example at one on a sleeping disk.
    private nonisolated static func begin(_ folder: String, _ reach: Reach) async -> Begun {
        await withCheckedContinuation { continuation in
            DispatchQueue.global(qos: .utility).async {
                let isLeftOut = reach == .notFar && isFar(folder)
                continuation.resume(
                    returning: Begun(handle: isLeftOut ? nil : Handle(folder), isLeftOut: isLeftOut))
            }
        }
    }

    private nonisolated static func isFar(_ folder: String) -> Bool {
        var about = statfs()
        return statfs(folder, &about) == 0 && about.f_flags & UInt32(MNT_LOCAL) == 0
    }
}
