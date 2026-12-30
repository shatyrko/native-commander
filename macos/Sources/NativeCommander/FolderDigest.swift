import CNativeCommander
import Foundation
import Observation

/// What is in a folder and everything below it, as far as it is known.
struct FolderFacts: Sendable {
    struct Sum: Sendable, Equatable {
        var files: UInt64 = 0
        var bytes: UInt64 = 0
    }

    struct Entry: Sendable, Equatable {
        /// The path from the folder.
        let below: String
        let sum: Sum
        /// Only of one of the latest or largest files.
        let modified: Date?
        let isFolder: Bool
    }

    /// What files are for, in the order of the core.
    enum Class: Int, CaseIterable, Sendable {
        case pictures, video, audio, documents, code, archives, programs, other
    }

    var total = Sum()
    var folders: UInt64 = 0
    var unreadable: UInt64 = 0
    var otherDisks: UInt64 = 0
    var classes: [Class: Sum] = [:]
    /// The largest things that lie directly in the folder.
    var parts: [Entry] = []
    var largest: [Entry] = []
    var latest: [Entry] = []
    var isRunning = true

    var files: UInt64 { total.files }
    var bytes: UInt64 { total.bytes }

    static let mostParts = 9
}

/// Counts what is in a folder and in everything below it. The threads of the core do that; this says on the
/// main thread what is new. Whoever lets go of it ends the counting.
@MainActor
@Observable
final class FolderDigest {
    /// Whether to count everywhere, or not in a folder that comes over a network: there it costs much, and
    /// somebody should have asked for it.
    enum Reach { case everywhere, notFar }

    /// Only how large these folders inside are; `take(into:)` tells that.
    struct Inside: Sendable {
        var folders: [String]
        /// Also folders that belong to another disk.
        var otherDisks = false
    }

    let folder: String
    let reach: Reach
    /// Nothing until something was counted.
    private(set) var facts: FolderFacts?
    /// The folder is on a network, and nobody asked to count there.
    private(set) var isLeftOut = false
    private(set) var isDone = false
    @ObservationIgnored private var handle: Handle?
    @ObservationIgnored private var work: Task<Void, Never>?
    @ObservationIgnored var onProgress: () -> Void = {}

    /// The core may be asked from any thread.
    private final class Handle: @unchecked Sendable {
        let raw: OpaquePointer

        init?(_ folder: String, _ inside: Inside?) {
            var error = NcError()
            let bytes = Array(folder.utf8)
            let raw =
                if let inside {
                    Archives.withTexts(inside.folders) {
                        nc_digest_start_of(
                            bytes, bytes.count, $0.baseAddress, $0.count, inside.otherDisks, &error)
                    }
                } else {
                    nc_digest_start(bytes, bytes.count, &error)
                }
            guard let raw else { return nil }
            self.raw = raw
        }

        deinit { nc_digest_free(raw) }

        var facts: FolderFacts? {
            guard let view = nc_digest_view(raw, FolderFacts.mostParts) else { return nil }
            defer { nc_digest_view_free(view) }
            return FolderFacts(view.pointee)
        }
    }

    private struct Begun: Sendable {
        var handle: Handle?
        var isLeftOut = false
    }

    init(_ folder: String, _ reach: Reach, _ inside: Inside? = nil) {
        (self.folder, self.reach) = (folder, reach)
        work = Task { [weak self] in
            let begun = await Self.begin(folder, reach, inside)
            self?.isLeftOut = begun.isLeftOut
            self?.handle = begun.handle
            // Most folders are counted soon.
            var pause = 10
            while !Task.isCancelled, let facts = begun.handle?.facts {
                self?.facts = facts
                guard facts.isRunning, self != nil else { break }
                self?.onProgress()
                try? await Task.sleep(for: .milliseconds(pause))
                pause = min(pause * 2, 60)
            }
            guard !Task.isCancelled else { return }
            self?.isDone = true
            self?.onProgress()
        }
    }

    deinit { work?.cancel() }

    /// Waits a little. Mostly everything is counted by then, and nothing moves any more on the page.
    func settle() async {
        for _ in 0..<12 where !isDone { try? await Task.sleep(for: .milliseconds(10)) }
    }

    /// Fills the sizes of the folders in a listing of the same folder. Says whether one is new.
    func take(into listing: Listing) -> Bool {
        handle.map { listing.takeSizes(of: $0.raw) } ?? false
    }

    /// The first look at a folder may take long, for example at one on a sleeping disk.
    private nonisolated static func begin(_ folder: String, _ reach: Reach, _ inside: Inside?) async
        -> Begun
    {
        await withCheckedContinuation { continuation in
            DispatchQueue.global(qos: .utility).async {
                let isLeftOut = reach == .notFar && isFar(folder)
                continuation.resume(
                    returning: Begun(
                        handle: isLeftOut ? nil : Handle(folder, inside), isLeftOut: isLeftOut))
            }
        }
    }

    private nonisolated static func isFar(_ folder: String) -> Bool {
        var about = statfs()
        return statfs(folder, &about) == 0 && about.f_flags & UInt32(MNT_LOCAL) == 0
    }
}

extension FolderFacts {
    fileprivate init(_ view: NcDigestView) {
        func sum(_ raw: NcSum) -> Sum { Sum(files: raw.files, bytes: raw.bytes) }
        func entries(_ start: UnsafePointer<NcDigestEntry>?, _ count: Int) -> [Entry] {
            UnsafeBufferPointer(start: start, count: count).map { raw in
                let below = UnsafeBufferPointer(start: raw.below, count: raw.below_length)
                return Entry(
                    below: String(decoding: below, as: UTF8.self), sum: sum(raw.sum),
                    modified: raw.modified == 0
                        ? nil : Date(timeIntervalSince1970: Double(raw.modified)),
                    isFolder: raw.is_folder)
            }
        }
        total = sum(view.total)
        folders = view.folders
        unreadable = view.unreadable
        otherDisks = view.other_disks
        withUnsafeBytes(of: view.classes) { raw in
            for (kind, one) in zip(Class.allCases, raw.bindMemory(to: NcSum.self)) where one.files > 0 {
                classes[kind] = sum(one)
            }
        }
        parts = entries(view.parts, view.part_count)
        largest = entries(view.largest, view.largest_count)
        latest = entries(view.latest, view.latest_count)
        isRunning = view.running
    }
}
