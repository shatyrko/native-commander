import CNativeCommander
import Foundation
import Observation

/// Two folders with everything in them, and what to do about their differences. The core compares them on
/// threads of its own; this object asks it what is new. Nobody has to end it: when it goes away, the comparing
/// ends.
@MainActor
@Observable
final class Comparison {
    enum Hand: UInt32, Sendable {
        case left, right
    }

    enum Difference: UInt8, Sendable {
        case same, onlyLeft, onlyRight, leftNewer, rightNewer
        /// Nobody can say which one is newer.
        case different
        /// A file here, a folder there.
        case kinds
        case unreadable

        var bit: UInt32 { 1 << UInt32(rawValue) }
    }

    enum Wish: UInt8, Sendable {
        case nothing, toRight, toLeft, deleteLeft, deleteRight
    }

    enum Course: UInt32, Sendable {
        case toRight, bothWays, toLeft
    }

    struct Side: Sendable {
        let isThere: Bool
        let isFolder: Bool
        let size: UInt64
        let files: UInt64
        let modified: Date

        fileprivate init(_ raw: NcSide) {
            isThere = raw.is_there
            isFolder = raw.is_there && raw.kind == UInt8(NC_KIND_FOLDER.rawValue)
            (size, files) = (raw.size, raw.files)
            modified = Date(timeIntervalSince1970: Double(raw.modified))
        }
    }

    struct Line: Sendable {
        /// The path from the folders.
        let below: String
        let left: Side
        let right: Side
        let difference: Difference
        let wish: Wish
        /// The contents are still being read.
        let isOpen: Bool

        var isFolder: Bool { left.isFolder || right.isFolder }
        func side(_ hand: Hand) -> Side { hand == .left ? left : right }
    }

    struct Tally: Equatable, Sendable {
        var lines: UInt64 = 0
        var files: UInt64 = 0
        var bytes: UInt64 = 0

        static func + (one: Tally, two: Tally) -> Tally {
            Tally(lines: one.lines + two.lines, files: one.files + two.files, bytes: one.bytes + two.bytes)
        }
    }

    struct State: Equatable, Sendable {
        var isRunning = true
        /// The lines are there.
        var isMatched = false
        /// Found on both sides.
        var files: UInt64 = 0
        /// Of the contents, from 0 to 1.
        var read = 0.0
        /// How many lines there are of each difference.
        var differences = [UInt64](repeating: 0, count: 8)
        var wishes = [Tally](repeating: Tally(), count: 5)
        var newerLost: UInt64 = 0
        var version: UInt64 = 0

        func count(_ difference: Difference) -> UInt64 { differences[Int(difference.rawValue)] }
        func wish(_ wish: Wish) -> Tally { wishes[Int(wish.rawValue)] }
    }

    private(set) var state = State()
    /// Why the two cannot be compared at all.
    private(set) var problem = ""
    /// Grows when there are other lines, or when lines have changed.
    private(set) var revision = 0
    @ObservationIgnored var onChange: () -> Void = {}

    /// Everyone may ask the core on every thread, and the last one who knows it frees it.
    private final class Handle: @unchecked Sendable {
        let core: OpaquePointer
        init(_ core: OpaquePointer) { self.core = core }
        deinit { nc_comparison_free(core) }
    }

    @ObservationIgnored private var handle: Handle?
    // What was wanted before the comparing has begun.
    @ObservationIgnored private var mask: UInt32
    @ObservationIgnored private var course: (Course, isMirror: Bool)
    private static let lookEvery = Duration.milliseconds(60)

    /// `without` are names that are left out: node_modules; .*
    /// `mask` says which differences are shown: bits by Difference.
    init(
        _ left: String, _ right: String, contents: Bool, without: String, mask: UInt32, _ course: Course,
        isMirror: Bool
    ) {
        (self.mask, self.course) = (mask, (course, isMirror))
        Task { [weak self] in
            // A folder on a server can take a while to answer.
            let begun = await Paths.inBackground { Self.begin(left, right, contents, without) }
            guard let self else { return }
            switch begun {
            case .success(let handle): start(handle)
            case .failure(let failure):
                problem = failure.message
                state.isRunning = false
                onChange()
            }
        }
    }

    private struct Failure: Error {
        let message: String
    }

    nonisolated private static func begin(
        _ left: String, _ right: String, _ contents: Bool, _ without: String
    ) -> Result<Handle, Failure> {
        var error = NcError()
        let (left, right, without) = (Array(left.utf8), Array(right.utf8), Array(without.utf8))
        let core = nc_comparison_start(
            left, left.count, right, right.count, contents, without, without.count, &error)
        guard let core else { return .failure(Failure(message: message(of: error))) }
        return .success(Handle(core))
    }

    private func start(_ handle: Handle) {
        self.handle = handle
        nc_comparison_show(handle.core, mask)
        nc_comparison_arrange(handle.core, course.0.rawValue, course.isMirror)
        look()
        Task { [weak self] in
            while self?.state.isRunning == true {
                try? await Task.sleep(for: Self.lookEvery)
                self?.look()
            }
        }
    }

    private func look() {
        guard let handle else { return }
        let view = nc_comparison_view(handle.core)
        var new = State()
        (new.isRunning, new.isMatched) = (view.running, view.matched)
        new.files = view.files.0 + view.files.1
        new.read = view.to_read == 0 ? 0 : Double(view.read) / Double(view.to_read)
        new.differences = withUnsafeBytes(of: view.differences) { Array($0.bindMemory(to: UInt64.self)) }
        new.wishes = withUnsafeBytes(of: view.wishes) { raw in
            raw.bindMemory(to: NcTally.self).map { Tally(lines: $0.lines, files: $0.files, bytes: $0.bytes) }
        }
        (new.newerLost, new.version) = (view.newer_lost, view.version)
        guard new != state else { return }
        if new.version != state.version || new.isMatched != state.isMatched { revision += 1 }
        state = new
        onChange()
    }

    // MARK: The lines that are shown

    func show(_ mask: UInt32) {
        self.mask = mask
        guard let handle else { return }
        nc_comparison_show(handle.core, mask)
        revision += 1
        look()
    }

    var count: Int { handle.map { nc_comparison_count($0.core) } ?? 0 }

    func lines(from first: Int, count: Int) -> [Line] {
        guard let handle, let found = nc_comparison_lines(handle.core, first, count) else { return [] }
        defer { nc_comparison_lines_free(found) }
        return (0..<found.pointee.count).map { index in
            let raw = found.pointee.lines[index]
            let below = UnsafeBufferPointer(start: raw.below.bytes, count: raw.below.length)
            return Line(
                below: String(decoding: below, as: UTF8.self), left: Side(raw.left), right: Side(raw.right),
                difference: Difference(rawValue: raw.difference) ?? .unreadable,
                wish: Wish(rawValue: raw.wish) ?? .nothing, isOpen: raw.is_open)
        }
    }

    // MARK: What to do

    /// New first wishes for all lines. With `isMirror` one side becomes the same as the other.
    func arrange(_ course: Course, isMirror: Bool) {
        self.course = (course, isMirror)
        guard let handle else { return }
        nc_comparison_arrange(handle.core, course.rawValue, isMirror)
        look()
    }

    /// Each of these shown lines gets the wish if it can have it.
    func wish(_ shown: IndexSet, _ wish: Wish) {
        guard let handle, !shown.isEmpty else { return }
        let numbers = Array(shown)
        _ = nc_comparison_wish(handle.core, numbers, numbers.count, UInt32(wish.rawValue))
        look()
    }

    func wishNext(_ shown: Int) {
        guard let handle else { return }
        _ = nc_comparison_wish_next(handle.core, shown)
        look()
    }

    /// A plan for everything that is to be copied to this side; 0 if that is impossible.
    func plan(_ operations: Operations, to hand: Hand, _ check: Operations.Check, problem: inout String)
        -> Operations.PlanID
    {
        guard let handle else { return 0 }
        return operations.plan(handle.core, to: hand, check, problem: &problem)
    }

    /// What is to go away on this side.
    func unwanted(_ hand: Hand) -> [String] {
        guard let handle else { return [] }
        let found = nc_comparison_unwanted(handle.core, hand.rawValue)
        defer { nc_bytes_free(found) }
        guard found.length > 0 else { return [] }
        return UnsafeBufferPointer(start: found.data, count: found.length)
            .split(separator: 0).map { String(decoding: $0, as: UTF8.self) }
    }
}
