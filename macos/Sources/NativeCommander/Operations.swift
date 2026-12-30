import CNativeCommander
import Foundation
import Observation

/// The engine of the core that copies, moves, renames and throws away, as the window sees it: commands go
/// in, and pictures of what is happening come out. Nothing here waits for a disk.
@MainActor
@Observable
final class Operations {
    typealias PlanID = UInt64
    typealias JobID = UInt64

    enum Transfer: UInt32 {
        case copy, move
        /// The sources are archives, and what is in them is copied.
        case unpack
    }

    enum Relation: UInt8 {
        case identical, sourceNewer, sourceOlder, differentSameTime, folderOverFile, fileOverFolder
        case bothFolders, sameItem
    }

    enum Answer: UInt8 {
        case none, skip, replace, keepBoth, merge, replaceWhole
    }

    /// Which copies are read back from the disk and compared with their originals.
    enum Check: UInt8, Codable, CaseIterable {
        case never
        /// Of a move to another disk, before the originals go.
        case moves
        case always
    }

    /// How exactly to copy or to move.
    struct Manner: Equatable {
        /// Names in the folders that are left out: node_modules; *.tmp. Not for a move.
        var without = ""
        var check = Check.moves
        /// The destination is made if it does not exist.
        var makesDestination = false
    }

    enum Contents: UInt8 {
        case unknown, comparing, same, different, unreadable
    }

    struct Side {
        let isFolder: Bool
        let size: UInt64
        let modified: Date
    }

    struct Conflict: Identifiable {
        /// Its place in the plan, or the number of the question of a job.
        let id: Int
        let source: String
        let target: String
        let relation: Relation
        let from: Side
        let to: Side
        let holdsSource: Bool
        let answer: Answer
        let contents: Contents
        /// Files that would go away with the whole folder; nothing while they are counted.
        let vanishing: UInt64?

        func fits(_ answer: Answer) -> Bool {
            switch answer {
            case .none: false
            case .skip, .keepBoth: true
            case .replace: relation != .bothFolders && relation != .sameItem && !holdsSource
            case .merge: relation == .bothFolders
            case .replaceWhole: relation == .bothFolders && !holdsSource
            }
        }
    }

    enum Trouble: UInt8 {
        case intoItself, alreadyThere, nameNotPossible, sameName, unreadable, tooLarge, notAFile
        case missing, noTrash, leadsOut, locked, notAnArchive
    }

    struct Problem {
        let kind: Trouble
        let path: String
    }

    struct Disk {
        let name: String
        let free: UInt64
    }

    struct Plan {
        enum State: UInt8 {
            case counting, ready, failed
        }

        let state: State
        let failure: String
        let version: UInt64
        let files: UInt64
        let folders: UInt64
        let bytes: UInt64
        /// Files and folders that `Manner.without` takes away.
        let leftOut: UInt64
        let bytesToDo: UInt64
        let bytesNeeded: UInt64
        let fits: Bool
        let to: Disk?
        /// It does not exist yet.
        let makesDestination: Bool
        let hasTrash: Bool
        /// The first ones only.
        let problems: [Problem]
        let conflictCount: Int
        /// Without an answer.
        let openCount: Int

        /// An archive that needs a password. Without it, only what is not locked comes out.
        var lockedArchive: String? { problems.first { $0.kind == .locked }?.path }
    }

    enum JobKind: UInt8 {
        case copy, move, trash, delete, rename, makeFolder, makeFile, undo, redo, unpack, pack, writeFile
        case mode
    }

    enum JobState: UInt8 {
        case waiting, running, paused, finishing, needsAnswer, done, doneWithFailures, cancelled
        case interrupted, away
    }

    struct Amount {
        var total: UInt64 = 0
        var done: UInt64 = 0
        var skipped: UInt64 = 0
        var failed: UInt64 = 0

        init(_ raw: NcAmount) {
            total = raw.total
            done = raw.done
            skipped = raw.skipped
            failed = raw.failed
        }

        var share: Double {
            total == 0 ? 0 : min(1, Double(done + skipped + failed) / Double(total))
        }
    }

    struct Failure: Identifiable {
        enum Kind: UInt8 {
            case system, noTrash, changed, taken, notPossible, missing, locked, damaged
        }

        let id: Int
        let kind: Kind
        let path: String
        let reason: String
    }

    struct Job: Identifiable {
        let id: JobID
        let kind: JobKind
        let state: JobState
        /// The name of the disk.
        let waitsFor: String
        let isCounting: Bool
        let folder: String
        let firstName: String
        let items: UInt64
        let files: Amount
        let bytes: Amount
        /// Copies that were read back and are right.
        let checked: UInt64
        let isChecking: Bool
        let current: String
        let speed: UInt64
        let secondsLeft: UInt64?
        let failures: [Failure]
        let failureCount: Int
        let failedSources: [String]
        let notes: [String]
        let questions: [Conflict]
        let created: [String]
        let canRetry: Bool

        var isOver: Bool {
            state == .done || state == .doneWithFailures || state == .cancelled
        }

        var isActive: Bool {
            !isOver && state != .interrupted
        }

        /// From 0 to 1; nothing while it cannot be known.
        var share: Double? {
            if isCounting { return nil }
            if bytes.total > 0 { return bytes.share }
            return files.total > 0 ? files.share : nil
        }
    }

    struct Expected {
        let name: String
        let isFolder: Bool
        let share: Double
    }

    /// Something that was done, now or in an earlier run of the program.
    struct Step: Identifiable {
        enum State: UInt8 {
            case canUndo, canRedo
            /// It was undone, and something else was done after that.
            case undone
            case final, busy
        }

        let id: UInt64
        let what: Label
        /// The name that the first item was to get in `to`.
        let newName: String
        let from: String
        /// Empty for a job that brings nothing anywhere.
        let to: String
        let started: Date
        let state: State
    }

    /// What the permissions of several files have in common, with the bits of chmod.
    struct Modes {
        /// Bits that all of them have, and bits that at least one of them has.
        var all: UInt32 = 0
        var any: UInt32 = 0
        var files: UInt64 = 0
        var folders: UInt64 = 0
        /// They have no permissions of their own.
        var links: UInt64 = 0
        /// Those of somebody else.
        var foreign: UInt64 = 0
    }

    /// Which permissions to give and which to take. All others stay as they are.
    struct ModeChange: Equatable {
        var give: UInt32 = 0
        var take: UInt32 = 0
        /// Also for everything in the folders.
        var isInside = false
    }

    struct Label {
        let kind: JobKind
        let items: UInt64
        let firstName: String
    }

    /// The oldest first.
    private(set) var jobs: [Job] = []
    private(set) var undoLabel: Label?
    /// Names that are being changed. Whoever hears that a job has ended takes it out.
    @ObservationIgnored var renames: [JobID: (from: String, to: String)] = [:]
    private(set) var redoLabel: Label?
    /// Grows with every change of a plan or a job, so that a view that shows a plan looks again.
    private(set) var changes = 0

    /// Something about a plan or a job is different; at most about 20 times a second.
    @ObservationIgnored var onChange: () -> Void = {}
    /// Once for each job.
    @ObservationIgnored var onFinish: (Job) -> Void = { _ in }

    @ObservationIgnored private var engine: OpaquePointer?
    @ObservationIgnored private var finished: Set<JobID> = []
    @ObservationIgnored private var speeds: [JobID: [UInt64]] = [:]

    /// Lists of problems and failures are shown, not worked with. Nobody reads more.
    private static let mostShown = 200

    /// The engine calls a plain function from its own threads. There is one engine in the program.
    private static weak var current: Operations?

    init(folder: String) {
        var error = NcError()
        let state = Array((folder + "/operations").utf8)
        // Not used on macOS, but the engine wants a folder.
        let trash = Array((folder + "/trash").utf8)
        engine = nc_engine_new(
            state, state.count, trash, trash.count,
            { @Sendable _ in
                DispatchQueue.main.async {
                    MainActor.assumeIsolated { Operations.current?.look() }
                }
            }, nil, &error)
        Self.current = self
        look()
    }

    /// Stops all jobs at the next safe point. Unfinished ones are offered again after the next start.
    func close() {
        nc_engine_free(engine)
        engine = nil
    }

    // MARK: Copying and moving: first a plan, then a job

    /// 0 if this is impossible; `problem` then says why.
    func plan(
        _ kind: Transfer, _ sources: [String], to destination: String, newName: String,
        _ manner: Manner = Manner(), problem: inout String
    ) -> PlanID {
        var error = NcError()
        let (list, there, name) = (bytes(sources), Array(destination.utf8), Array(newName.utf8))
        let plan = Array(manner.without.utf8).withUnsafeBufferPointer { without in
            var manner = NcManner(
                without: NcText(bytes: without.baseAddress, length: without.count),
                check: manner.check.rawValue, make_destination: manner.makesDestination)
            return nc_plan_new(
                engine, kind.rawValue, list, list.count, there, there.count, name, name.count, &manner,
                &error)
        }
        problem = plan == 0 ? message(of: error) : ""
        return plan
    }

    /// For everything that is to be copied to one side of a comparison; 0 if that is impossible.
    func plan(
        _ comparison: OpaquePointer, to hand: Comparison.Hand, _ check: Check, problem: inout String
    ) -> PlanID {
        var error = NcError()
        let plan = nc_comparison_plan(
            engine, comparison, hand.rawValue, UInt32(check.rawValue), &error)
        problem = plan == 0 ? message(of: error) : ""
        return plan
    }

    /// Another folder and name; the sources are not counted again. False if it is impossible.
    func change(
        _ plan: PlanID, destination: String, newName: String, problem: inout String
    ) -> Bool {
        var error = NcError()
        let (there, name) = (Array(destination.utf8), Array(newName.utf8))
        let done =
            nc_plan_set_destination(engine, plan, there, there.count, &error)
            && nc_plan_set_new_name(engine, plan, name, name.count, &error)
        problem = done ? "" : message(of: error)
        return done
    }

    /// The answers stay.
    func setCheck(_ plan: PlanID, _ check: Check) {
        _ = nc_plan_set_check(engine, plan, UInt32(check.rawValue))
    }

    func plan(_ id: PlanID) -> Plan? {
        guard let view = nc_plan_view(engine, id) else { return nil }
        defer { nc_plan_view_free(view) }
        var raw = NcPlan()
        guard nc_plan_view_plan(view, &raw), let state = Plan.State(rawValue: raw.state) else {
            return nil
        }
        var volume = NcVolume()
        let disk =
            nc_plan_view_to(view, &volume)
            ? Disk(name: text(volume.name), free: volume.free) : nil
        var problems: [Problem] = []
        for index in 0..<min(raw.problem_count, Self.mostShown) {
            var problem = NcProblem()
            guard nc_plan_view_problem(view, index, &problem),
                let kind = Trouble(rawValue: problem.kind)
            else { break }
            problems.append(Problem(kind: kind, path: text(problem.path)))
        }
        return Plan(
            state: state, failure: text(raw.failure.reason), version: raw.version,
            files: raw.files, folders: raw.folders, bytes: raw.bytes, leftOut: raw.left_out,
            bytesToDo: raw.bytes_to_do, bytesNeeded: raw.bytes_needed, fits: raw.fits, to: disk,
            makesDestination: raw.makes_destination, hasTrash: raw.has_trash,
            problems: problems, conflictCount: raw.conflict_count, openCount: raw.undecided_count)
    }

    func conflicts(of id: PlanID, from first: Int = 0, count: Int) -> [Conflict] {
        guard count > 0, let view = nc_plan_view(engine, id) else { return [] }
        defer { nc_plan_view_free(view) }
        var raw = [NcConflict](repeating: NcConflict(), count: count)
        let written = nc_plan_view_conflicts(view, first, count, &raw)
        return raw.prefix(written).enumerated().map { conflict($1, id: first + $0) }
    }

    func answer(_ plan: PlanID, version: UInt64, conflict: Int, _ answer: Answer) {
        _ = nc_plan_answer(engine, plan, version, conflict, UInt32(answer.rawValue))
        changes += 1
    }

    /// Every conflict of this relation.
    func answerAll(_ plan: PlanID, version: UInt64, _ relation: Relation, _ answer: Answer) {
        _ = nc_plan_answer_relation(
            engine, plan, version, UInt32(relation.rawValue), UInt32(answer.rawValue))
        changes += 1
    }

    /// Every conflict for which the answer is possible.
    func answerAll(_ plan: PlanID, version: UInt64, _ answer: Answer) {
        _ = nc_plan_answer_all(engine, plan, version, UInt32(answer.rawValue))
        changes += 1
    }

    /// The answers that nobody has to think about.
    func giveUsualAnswers(_ plan: PlanID, version: UInt64, _ kind: Transfer) {
        answerAll(plan, version: version, .identical, .skip)
        answerAll(plan, version: version, .bothFolders, .merge)
        if kind != .move {
            answerAll(plan, version: version, .sameItem, .keepBoth)
        }
    }

    func compareContents(_ plan: PlanID, version: UInt64, conflict: Int) {
        _ = nc_plan_compare_contents(engine, plan, version, conflict)
    }

    /// Where there is no trash, nothing can be replaced before the person has agreed to this.
    func allowReplacingForGood(_ plan: PlanID) {
        nc_plan_allow_replacing_for_good(engine, plan, true)
    }

    /// Compares again, after an archive got its password. The answers are forgotten.
    func lookAgain(_ plan: PlanID) {
        nc_plan_look_again(engine, plan)
        changes += 1
    }

    func drop(_ plan: PlanID) {
        nc_plan_discard(engine, plan)
    }

    /// 0 if the plan cannot start.
    func start(_ plan: PlanID) -> JobID {
        nc_plan_start(engine, plan)
    }

    // MARK: Everything else is a job at once; 0 if it is impossible

    @discardableResult
    func trash(_ paths: [String]) -> JobID {
        let list = bytes(paths)
        return nc_engine_trash(engine, list, list.count, nil)
    }

    @discardableResult
    func remove(_ paths: [String]) -> JobID {
        let list = bytes(paths)
        return nc_engine_delete_for_good(engine, list, list.count, nil)
    }

    /// Returns why it is impossible.
    func rename(_ path: String, to newName: String) -> String? {
        var error = NcError()
        let (old, name) = (Array(path.utf8), Array(newName.utf8))
        let job = nc_engine_rename(engine, old, old.count, name, name.count, &error)
        guard job != 0 else { return message(of: error) }
        renames[job] = (path, joined(parentOf(path), newName))
        return nil
    }

    /// `inside` may name folders in folders: a/b/c. Returns why it is impossible.
    func makeFolder(in parent: String, _ inside: String) -> String? {
        var error = NcError()
        let (parent, inside) = (Array(parent.utf8), Array(inside.utf8))
        let job = nc_engine_make_folder(
            engine, parent, parent.count, inside, inside.count, &error)
        return job == 0 ? message(of: error) : nil
    }

    func makeFile(in parent: String, _ name: String) -> String? {
        var error = NcError()
        let (parent, name) = (Array(parent.utf8), Array(name.utf8))
        let job = nc_engine_make_file(engine, parent, parent.count, name, name.count, &error)
        return job == 0 ? message(of: error) : nil
    }

    /// If the name is taken, the file gets a free one. Returns why it is impossible.
    func writeFile(in parent: String, _ name: String, _ contents: Data) -> String? {
        var error = NcError()
        let (parent, name) = (Array(parent.utf8), Array(name.utf8))
        let job = contents.withUnsafeBytes { contents in
            nc_engine_write_file(
                engine, parent, parent.count, name, name.count,
                contents.bindMemory(to: UInt8.self).baseAddress, contents.count, &error)
        }
        return job == 0 ? message(of: error) : nil
    }

    /// Returns why it is impossible.
    func changeModes(_ paths: [String], _ change: ModeChange) -> String? {
        var error = NcError()
        let list = bytes(paths)
        var raw = NcModeChange(give: change.give, take: change.take, inside: change.isInside)
        let job = nc_engine_change_mode(engine, list, list.count, &raw, &error)
        return job == 0 ? message(of: error) : nil
    }

    /// Asks the disk. Nothing if none of them is there.
    nonisolated static func modes(of paths: [String]) -> Modes? {
        var raw = NcModeSummary()
        let list = Array(paths.map { Array($0.utf8) }.joined(separator: [0]))
        guard nc_mode_summary(list, list.count, &raw) else { return nil }
        return Modes(
            all: raw.all, any: raw.any, files: raw.files, folders: raw.folders, links: raw.links,
            foreign: raw.foreign)
    }

    /// Makes an archive; the numbers are those of the core. `replace`: what has the name now goes to the
    /// trash, and otherwise the archive gets a free name. 0 if this is impossible.
    func pack(
        _ sources: [String], into folder: String, name: String, password: String, format: UInt32,
        level: UInt32, replace: Bool, problem: inout String
    ) -> JobID {
        var error = NcError()
        let list = bytes(sources)
        let (folder, name, key) = (Array(folder.utf8), Array(name.utf8), Array(password.utf8))
        let job = nc_engine_pack(
            engine, list, list.count, folder, folder.count, name, name.count, key, key.count, format, level,
            replace, &error)
        problem = job == 0 ? message(of: error) : ""
        return job
    }

    /// A name for a new archive of these things, without its ending.
    static func proposedName(_ sources: [String]) -> String {
        let list = Array(sources.map { Array($0.utf8) }.joined(separator: [0]))
        let name = nc_pack_proposed_name(list, list.count)
        defer { nc_bytes_free(name) }
        return String(decoding: UnsafeBufferPointer(start: name.data, count: name.length), as: UTF8.self)
    }

    @discardableResult
    func undo() -> JobID { nc_engine_undo(engine) }
    @discardableResult
    func redo() -> JobID { nc_engine_redo(engine) }

    /// The newest first. Any of them can be undone, whatever was done after it.
    func steps() -> [Step] {
        guard let view = nc_steps_view(engine) else { return [] }
        defer { nc_steps_view_free(view) }
        return (0..<nc_steps_view_count(view)).compactMap { index in
            var raw = NcStep()
            guard nc_steps_view_step(view, index, &raw), let kind = JobKind(rawValue: raw.kind) else {
                return nil
            }
            return Step(
                id: raw.id, what: Label(kind: kind, items: raw.items, firstName: text(raw.first_name)),
                newName: text(raw.new_name), from: text(raw.from), to: text(raw.to),
                started: Date(timeIntervalSince1970: Double(raw.started)),
                state: .init(rawValue: raw.state) ?? .final)
        }
    }

    @discardableResult
    func undo(_ step: Step) -> JobID { nc_engine_undo_step(engine, step.id) }
    @discardableResult
    func redo(_ step: Step) -> JobID { nc_engine_redo_step(engine, step.id) }

    // MARK: Jobs

    /// How fast a job was on its way, in bytes per second: one value for each hundredth of the way, and
    /// 0 for those that it jumped over.
    func speeds(of job: JobID) -> [UInt64] { speeds[job] ?? [] }

    private func rememberSpeed(of job: Job) {
        guard job.state == .running || job.state == .finishing, !job.isChecking, job.speed > 0,
            let share = job.share
        else { return }
        var way = speeds[job.id] ?? []
        let place = Int(min(max(share, 0), 1) * 99)
        if way.count <= place { way += Array(repeating: 0, count: place + 1 - way.count) }
        way[place] = way[place] == 0 ? job.speed : min(way[place], job.speed)
        speeds[job.id] = way
    }

    func pause(_ job: JobID) { nc_job_pause(engine, job) }
    func resume(_ job: JobID) { nc_job_resume(engine, job) }
    func startNow(_ job: JobID) { nc_job_start_now(engine, job) }

    func cancel(_ job: Job) {
        if job.state == .interrupted {
            nc_job_clean_up(engine, job.id)
        } else {
            nc_job_cancel(engine, job.id)
        }
    }

    func retryFailed(_ job: JobID) {
        if nc_job_retry_failed(engine, job) != 0 {
            dismiss(job)
        }
    }

    func answer(_ job: JobID, question: Int, _ answer: Answer) {
        _ = nc_job_answer(engine, job, UInt32(question), UInt32(answer.rawValue))
    }

    func answerAll(_ job: JobID, _ answer: Answer) {
        _ = nc_job_answer_all(engine, job, UInt32(answer.rawValue))
    }

    /// Forgets a job that is over.
    func dismiss(_ job: JobID) { nc_job_clear(engine, job) }
    func dismissFinished() { nc_engine_clear_finished(engine) }

    /// What jobs are going to create directly in this folder.
    func expected(in folder: String) -> [Expected] {
        let folder = Array(folder.utf8)
        guard let view = nc_expected_view(engine, folder, folder.count) else { return [] }
        defer { nc_expected_view_free(view) }
        return (0..<nc_expected_view_count(view)).compactMap { index in
            var raw = NcExpected()
            guard nc_expected_view_item(view, index, &raw) else { return nil }
            let share =
                raw.bytes_total == 0 ? 0 : Double(raw.bytes_done) / Double(raw.bytes_total)
            return Expected(name: text(raw.name), isFolder: raw.is_folder, share: share)
        }
    }

    /// Reads all jobs again and says what is new.
    func look() {
        guard let view = nc_jobs_view(engine) else { return }
        defer { nc_jobs_view_free(view) }
        jobs = (0..<nc_jobs_view_count(view)).compactMap { job(at: $0, in: view) }
        undoLabel = label { nc_jobs_view_undo(view, $0) }
        redoLabel = label { nc_jobs_view_redo(view, $0) }
        jobs.forEach(rememberSpeed)
        speeds = speeds.filter { id, _ in jobs.contains { $0.id == id } }
        changes += 1

        let over = jobs.filter(\.isOver)
        let new = over.filter { finished.insert($0.id).inserted }
        finished.formIntersection(over.map(\.id))
        onChange()
        for job in new {
            // Names, new folders and what worked without trouble do not have to stay in the list.
            if job.state == .done && job.kind != .copy && job.kind != .move && job.notes.isEmpty {
                dismiss(job.id)
            }
            onFinish(job)
        }
    }

    private func label(_ ask: (UnsafeMutablePointer<NcLabel>) -> Bool) -> Label? {
        var raw = NcLabel()
        guard ask(&raw), let kind = JobKind(rawValue: raw.kind) else { return nil }
        return Label(kind: kind, items: raw.items, firstName: text(raw.first_name))
    }

    private func job(at place: Int, in view: OpaquePointer) -> Job? {
        var raw = NcJob()
        guard nc_jobs_view_job(view, place, &raw), let kind = JobKind(rawValue: raw.kind),
            let state = JobState(rawValue: raw.state)
        else { return nil }
        func some<T>(_ count: Int, _ read: (Int) -> T?) -> [T] {
            (0..<min(count, Self.mostShown)).compactMap(read)
        }
        let failures = some(raw.failure_count) { index in
            var failure = NcFailure()
            guard nc_jobs_view_failure(view, place, index, &failure) else { return Failure?.none }
            return Failure(
                id: index, kind: .init(rawValue: failure.kind) ?? .system,
                path: text(failure.path), reason: text(failure.reason))
        }
        // All of them: they stay selected in the list.
        let failedSources = (0..<raw.failed_source_count).compactMap { index in
            var path = NcText()
            return nc_jobs_view_failed_source(view, place, index, &path) ? text(path) : nil
        }
        let notes = some(raw.note_count) { index in
            var note = NcNote()
            return nc_jobs_view_note(view, place, index, &note) ? text(of: note) : nil
        }
        let questions = some(raw.question_count) { index in
            var question = NcConflict()
            guard nc_jobs_view_question(view, place, index, &question) else {
                return Conflict?.none
            }
            return conflict(question, id: Int(question.question))
        }
        let created = some(raw.created_count) { index in
            var path = NcText()
            return nc_jobs_view_created(view, place, index, &path) ? text(path) : nil
        }
        return Job(
            id: raw.id, kind: kind, state: state, waitsFor: text(raw.waits_for),
            isCounting: raw.counting, folder: text(raw.folder), firstName: text(raw.first_name),
            items: raw.items, files: Amount(raw.files), bytes: Amount(raw.bytes), checked: raw.checked,
            isChecking: raw.checking,
            current: text(raw.current), speed: raw.speed,
            secondsLeft: raw.has_remaining ? raw.remaining_seconds : nil, failures: failures,
            failureCount: raw.failure_count, failedSources: failedSources, notes: notes,
            questions: questions, created: created, canRetry: raw.can_retry)
    }

    private func conflict(_ raw: NcConflict, id: Int) -> Conflict {
        func date(_ seconds: Int64, _ nanos: UInt32) -> Date {
            Date(timeIntervalSince1970: Double(seconds) + Double(nanos) / 1e9)
        }
        let folder = UInt8(NC_KIND_FOLDER.rawValue)
        return Conflict(
            id: id, source: text(raw.source), target: text(raw.target),
            relation: .init(rawValue: raw.relation) ?? .differentSameTime,
            from: Side(
                isFolder: raw.source_kind == folder, size: raw.source_size,
                modified: date(raw.source_modified_seconds, raw.source_modified_nanos)),
            to: Side(
                isFolder: raw.target_kind == folder, size: raw.target_size,
                modified: date(raw.target_modified_seconds, raw.target_modified_nanos)),
            holdsSource: raw.holds_source, answer: .init(rawValue: raw.answer) ?? .none,
            contents: .init(rawValue: raw.contents) ?? .unknown,
            vanishing: raw.has_vanishing ? raw.vanishing : nil)
    }

    private func text(of note: NcNote) -> String {
        let first = "“\((text(note.first) as NSString).lastPathComponent)”"
        let who = note.count == 1 ? first : "\(first) and \(Texts.items(note.count - 1)) more"
        return switch UInt32(note.kind) {
        case NC_NOTE_DETAILS.rawValue: "\(who): permissions or dates could not be copied"
        case NC_NOTE_CHANGED_MEANWHILE.rawValue: "\(who): changed while it was copied"
        case NC_NOTE_LEFT_BEHIND.rawValue:
            "\(who): may contain an unfinished hidden file, because the disk was not connected"
        case NC_NOTE_NO_JOURNAL.rawValue: "This job cannot be undone"
        default: "The disk did not confirm that everything is stored. Eject it before removing it"
        }
    }

    private func text(_ raw: NcText) -> String {
        String(decoding: UnsafeBufferPointer(start: raw.bytes, count: raw.length), as: UTF8.self)
    }

    /// A list of texts with a zero byte between two of them.
    private func bytes(_ texts: [String]) -> [UInt8] {
        Array(texts.map { Array($0.utf8) }.joined(separator: [0]))
    }
}

/// The message of an error of the core.
func message(of error: NcError) -> String {
    withUnsafeBytes(of: error.message) { bytes in
        String(decoding: bytes.prefix { $0 != 0 }, as: UTF8.self)
    }
}
