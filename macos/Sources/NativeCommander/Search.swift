import CNativeCommander
import Foundation

/// What to look for, as the search bar asks for it.
struct SearchQuery: Equatable {
    enum Kinds: UInt8, CaseIterable {
        case all, files, folders

        var title: String {
            switch self {
            case .all: "Files and Folders"
            case .files: "Only Files"
            case .folders: "Only Folders"
            }
        }
    }

    enum Changed: CaseIterable {
        case anyTime, today, week, month, year

        var title: String {
            switch self {
            case .anyTime: "Any Time"
            case .today: "Changed Today"
            case .week: "Changed in the Last 7 Days"
            case .month: "Changed in the Last 30 Days"
            case .year: "Changed in the Last Year"
            }
        }

        /// The second since 1970 after which something must have changed; 0 for any time.
        var seconds: Int64 {
            let calendar = Calendar.current
            let today = calendar.startOfDay(for: Date())
            let day: Date? =
                switch self {
                case .anyTime: nil
                case .today: today
                case .week: calendar.date(byAdding: .day, value: -6, to: today)
                case .month: calendar.date(byAdding: .day, value: -29, to: today)
                case .year: calendar.date(byAdding: .year, value: -1, to: today)
                }
            return day.map { Int64($0.timeIntervalSince1970) } ?? 0
        }
    }

    enum Size: CaseIterable {
        case any, small, medium, large, huge

        var title: String {
            switch self {
            case .any: "Any Size"
            case .small: "Up to 1 MB"
            case .medium: "1 to 100 MB"
            case .large: "100 MB to 1 GB"
            case .huge: "Larger than 1 GB"
            }
        }

        /// 0 means no limit.
        var bytes: (least: UInt64, most: UInt64) {
            let megabyte: UInt64 = 1_000_000
            return switch self {
            case .any: (0, 0)
            case .small: (0, megabyte)
            case .medium: (megabyte, 100 * megabyte)
            case .large: (100 * megabyte, 1000 * megabyte)
            case .huge: (1000 * megabyte, 0)
            }
        }
    }

    var name = ""
    var contents = ""
    /// "pdf, tar.gz"
    var extensions = ""
    var kinds = Kinds.all
    var changed = Changed.anyTime
    var size = Size.any
    var isRegex = false
    var isCaseSensitive = false
    var isOnlyHere = false
    var withHidden = false
    var skipsIgnored = false
    var withArchives = false

    private var trimmedName: String { name.trimmingCharacters(in: .whitespaces) }

    /// Whether there is nothing to look for yet.
    var isEmpty: Bool {
        trimmedName.isEmpty && contents.isEmpty && extensions.isEmpty && kinds == .all && changed == .anyTime
            && size == .any
    }

    /// Every file, and nothing else is asked for: the folder and all below it as one list.
    static func flat(withHidden: Bool) -> SearchQuery {
        var query = SearchQuery()
        query.kinds = .files
        query.withHidden = withHidden
        return query
    }
    var isFlat: Bool { self == .flat(withHidden: withHidden) }

    /// For the tab.
    func title(in folder: String) -> String {
        if isFlat { return "All in \(folder)" }
        return "Search: " + (trimmedName.isEmpty ? contents.isEmpty ? folder : contents : trimmedName)
    }
}

/// A search in a folder and everything below it. It runs on threads of the core; this says on the main
/// thread what is new. What it finds becomes a listing like that of a folder.
@MainActor
final class Search {
    struct Problem: Error { let message: String }

    let folder: String
    let query: SearchQuery
    var onProgress: () -> Void = {}
    var onList: (Listing) -> Void = { _ in }

    /// Shared with the threads that make a listing.
    private final class Handle: @unchecked Sendable {
        let raw: OpaquePointer
        init(_ raw: OpaquePointer) { self.raw = raw }
        deinit { nc_search_free(raw) }
    }

    private let handle: Handle
    private var loop: Task<Void, Never>?
    private var sinceList = Stopwatch()
    private var listedVersion: UInt64 = 0
    private var listTook = 0.0
    private var isListing = false
    private var wasListed = false

    /// How often the window asks how far a search is.
    private static let lookEvery = Duration.milliseconds(40)
    /// A search that is through sooner shows its results only once, in their final order.
    private static let firstListAfter = 150.0

    /// Fails if a regular expression is wrong.
    init(in folder: String, for query: SearchQuery) throws {
        self.folder = folder
        self.query = query
        let texts = [folder, query.name, query.contents, query.extensions].map { Array($0.utf8) }
        var error = NcError()
        let raw = texts[0].withUnsafeBufferPointer { folder in
            texts[1].withUnsafeBufferPointer { name in
                texts[2].withUnsafeBufferPointer { contents in
                    texts[3].withUnsafeBufferPointer { extensions in
                        var wanted = NcQuery()
                        (wanted.name, wanted.name_length) = (name.baseAddress, name.count)
                        (wanted.contents, wanted.contents_length) = (contents.baseAddress, contents.count)
                        (wanted.extensions, wanted.extensions_length) = (
                            extensions.baseAddress, extensions.count
                        )
                        (wanted.min_size, wanted.max_size) = query.size.bytes
                        wanted.changed_after = query.changed.seconds
                        wanted.kinds = query.kinds.rawValue
                        wanted.regex = query.isRegex
                        wanted.case_sensitive = query.isCaseSensitive
                        wanted.only_here = query.isOnlyHere
                        wanted.hidden = query.withHidden
                        wanted.skip_ignored = query.skipsIgnored
                        wanted.archives = query.withArchives
                        return nc_search_start(folder.baseAddress, folder.count, &wanted, &error)
                    }
                }
            }
        }
        guard let raw else { throw Problem(message: error.text) }
        handle = Handle(raw)
        goOn()
    }

    deinit { loop?.cancel() }

    var progress: NcSearchProgress { nc_search_progress(handle.raw) }

    func stop() { nc_search_stop(handle.raw) }

    private func goOn() {
        guard loop == nil else { return }
        loop = Task { [weak self] in
            repeat { try? await Task.sleep(for: Self.lookEvery) } while !Task.isCancelled && self?.look() == true
            self?.loop = nil
        }
    }

    /// Says whether to look again.
    private func look() -> Bool {
        let now = progress
        onProgress()
        // A long list takes a while to make, and that must stay a small part of the time.
        let pause = wasListed ? max(250, 5 * listTook) : Self.firstListAfter
        if now.version != listedVersion || !wasListed, !now.running || sinceList.milliseconds >= pause {
            list()
        }
        return now.running
    }

    /// Asks for everything that was found until now. The answer is `onList`.
    func list() {
        guard !isListing else {
            // The one that is being made may be too old by the time it comes.
            listedVersion = 0
            return
        }
        isListing = true
        listedVersion = progress.version
        let handle = handle
        Task { [weak self] in
            let stopwatch = Stopwatch()
            let listing = await Self.inBackground { Listing(taking: nc_search_listing(handle.raw)) }
            guard let self else { return }
            isListing = false
            wasListed = true
            listTook = stopwatch.milliseconds
            sinceList = Stopwatch()
            if let listing { onList(listing) }
            goOn()
        }
    }

    /// After something was done with files: what is gone leaves the results.
    func lookAgain() {
        let handle = handle
        Task { [weak self] in
            await Self.inBackground { nc_search_look_again(handle.raw) }
            self?.goOn()
        }
    }

    /// Something in the folder has another name. Both are full paths.
    func renamed(_ from: String, _ to: String) {
        guard let from = inside(of: folder, from), let to = inside(of: folder, to) else { return }
        let (before, after) = (Array(from.utf8), Array(to.utf8))
        nc_search_renamed(handle.raw, before, before.count, after, after.count)
        goOn()
    }

    private nonisolated static func inBackground<T: Sendable>(_ work: @escaping @Sendable () -> T) async -> T {
        await withCheckedContinuation { continuation in
            DispatchQueue.global(qos: .userInitiated).async { continuation.resume(returning: work()) }
        }
    }
}

extension NcError {
    var text: String {
        withUnsafeBytes(of: message) { bytes in
            String(decoding: bytes.prefix { $0 != 0 }, as: UTF8.self)
        }
    }
}
