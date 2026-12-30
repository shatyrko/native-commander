import SwiftUI

/// The plan of a copy or a move while a person looks at it.
@MainActor
@Observable
final class CopyModel {
    let operations: Operations
    let kind: Operations.Transfer
    let sources: [String]
    /// What a path without a slash at its beginning means.
    private let from: String

    var destination: String { didSet { if destination != oldValue { planLater() } } }
    var name: String { didSet { if name != oldValue { planLater() } } }

    private(set) var plan: Operations.Plan?
    private(set) var conflicts: [Operations.Conflict] = []
    /// Why this is impossible.
    private(set) var refusal = ""
    /// Pressed early: it starts as soon as everything is known.
    private(set) var isStarting = false
    private(set) var mayReplaceForGood = false

    @ObservationIgnored private(set) var id: Operations.PlanID = 0
    @ObservationIgnored private var answered: UInt64?
    @ObservationIgnored private var later: Task<Void, Never>?
    @ObservationIgnored private var isOver = false
    /// The person goes on without the password of an archive.
    @ObservationIgnored private var isWithoutLocked = false
    /// It wanted to start, but this archive needs a password. `unlocked` or `skipLocked` is the answer.
    @ObservationIgnored var onLocked: (String) -> Void = { _ in }
    /// The number of the job, or 0 if a person has left it.
    @ObservationIgnored var onEnd: (Operations.JobID) -> Void = { _ in }

    static let mostShown = 300

    init(
        _ operations: Operations, _ kind: Operations.Transfer, _ sources: [String],
        to destination: String
    ) {
        self.operations = operations
        self.kind = kind
        self.sources = sources
        self.destination = shortPath(destination)
        from = parentOf(sources[0])
        name = nameOf(sources[0])
        if kind == .copy, sources.count == 1, from == destination {
            // A free name to begin with; a person types another one over it.
            let (base, ending) = nameParts(name)
            name = base + " copy" + (ending.isEmpty ? "" : "." + ending)
        }
        makePlan()
    }

    var folder: String { typedPath(destination, from: from) }
    var verb: String {
        switch kind {
        case .copy: "Copy"
        case .move: "Move"
        case .unpack: "Extract"
        }
    }
    /// What comes out of an archive gets its name from there.
    var hasName: Bool { sources.count == 1 && kind != .unpack }
    var isPossible: Bool { refusal.isEmpty && plan?.state != .failed }
    var isCounting: Bool { plan?.state == .counting }
    var needsAnswers: Bool { (plan?.openCount ?? 0) > 0 }
    var title: String {
        sources.count == 1
            ? "\(verb) “\(nameOf(sources[0]))”" : "\(verb) \(Texts.items(sources.count))"
    }

    private func planLater() {
        later?.cancel()
        later = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(250))
            if !Task.isCancelled { self?.makePlan() }
        }
    }

    /// Every change of the path or the name changes the plan, and the answers start from the beginning.
    private func makePlan() {
        later?.cancel()
        later = nil
        let newName = hasName && name != nameOf(sources[0]) ? name : ""
        var problem = ""
        if id == 0 {
            id = operations.plan(kind, sources, to: folder, newName: newName, problem: &problem)
        } else {
            _ = operations.change(id, destination: folder, newName: newName, problem: &problem)
        }
        refusal = problem
        mayReplaceForGood = false
        look()
    }

    /// Something about the plan may have changed.
    func look() {
        guard !isOver, id != 0, refusal.isEmpty, let now = operations.plan(id) else { return }
        plan = now
        if now.state == .ready, now.conflictCount > 0, answered != now.version {
            answered = now.version
            operations.giveUsualAnswers(id, version: now.version, kind)
            plan = operations.plan(id)
        }
        conflicts =
            now.state == .ready
            ? operations.conflicts(of: id, count: min(now.conflictCount, Self.mostShown)) : []
        if isStarting, now.state != .counting {
            isStarting = false
            go()
        }
    }

    func answer(_ conflict: Operations.Conflict, _ answer: Operations.Answer) {
        guard let plan else { return }
        operations.answer(id, version: plan.version, conflict: conflict.id, answer)
        look()
    }

    func answerAll(_ answer: Operations.Answer) {
        guard let plan else { return }
        // Replacing all files means to put the folders together.
        if answer == .replace { operations.answerAll(id, version: plan.version, .merge) }
        operations.answerAll(id, version: plan.version, answer)
        look()
    }

    func compare(_ conflict: Operations.Conflict) {
        guard let plan else { return }
        operations.compareContents(id, version: plan.version, conflict: conflict.id)
    }

    func allowReplacingForGood() {
        operations.allowReplacingForGood(id)
        mayReplaceForGood = true
    }

    /// Starts, or remembers to start. It does nothing while a question is open.
    func go() {
        guard !isOver else { return }
        if later != nil { makePlan() }
        guard isPossible, let plan else { return }
        if plan.state == .counting {
            isStarting = true
        } else if let locked = plan.lockedArchive, !isWithoutLocked {
            onLocked(locked)
        } else if !needsAnswers {
            end(operations.start(id))
        }
    }

    /// The password was right: everything is compared again, and then it starts.
    func unlocked() {
        guard !isOver else { return }
        operations.lookAgain(id)
        isStarting = true
        look()
    }

    func skipLocked() {
        isWithoutLocked = true
        go()
    }

    func cancel() {
        guard !isOver else { return }
        operations.drop(id)
        end(0)
    }

    private func end(_ job: Operations.JobID) {
        isOver = true
        later?.cancel()
        onEnd(job)
    }
}

struct CopySheet: View {
    @Bindable var model: CopyModel
    /// Whether this window comes every time.
    @Binding var isAsking: Bool
    @FocusState private var focus: Field?

    private enum Field {
        case name, destination
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text(model.title).font(.headline).lineLimit(1).truncationMode(.middle)
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 8, verticalSpacing: 8) {
                GridRow {
                    Text("To").foregroundStyle(.secondary)
                    TextField("Folder", text: $model.destination).focused($focus, equals: .destination)
                }
                if model.hasName {
                    GridRow {
                        Text("Name").foregroundStyle(.secondary)
                        TextField("Name", text: $model.name).focused($focus, equals: .name)
                    }
                }
            }
            summary
            if !model.conflicts.isEmpty { taken }
            HStack {
                Toggle("Always ask before copying and moving", isOn: $isAsking)
                    .toggleStyle(.checkbox).controlSize(.small)
                Spacer()
                Button("Cancel") { model.cancel() }.keyboardShortcut(.cancelAction)
                Button(model.isStarting ? "Starting…" : model.verb) { model.go() }
                    .keyboardShortcut(.defaultAction)
                    .disabled(!model.isPossible || model.needsAnswers || model.isStarting)
            }
        }
        .padding(20)
        .frame(width: model.conflicts.isEmpty ? 520 : 660)
    }

    @ViewBuilder private var summary: some View {
        if !model.refusal.isEmpty {
            Label(model.refusal, systemImage: "xmark.octagon").foregroundStyle(.red)
        } else if let plan = model.plan {
            VStack(alignment: .leading, spacing: 6) {
                if plan.state == .failed {
                    Label(plan.failure, systemImage: "xmark.octagon").foregroundStyle(.red)
                } else {
                    HStack(spacing: 6) {
                        Text(amount(of: plan))
                        if plan.state == .counting { ProgressView().controlSize(.mini) }
                    }
                    if let disk = plan.to {
                        Text(room(on: disk, for: plan))
                            .font(.callout).foregroundStyle(plan.fits ? Color.secondary : .red)
                    }
                }
                ForEach(Texts.problems(of: plan), id: \.self) { problem in
                    Label(problem, systemImage: "exclamationmark.triangle")
                        .font(.callout).foregroundStyle(.orange)
                }
            }
            .fixedSize(horizontal: false, vertical: true)
        }
    }

    private func amount(of plan: Operations.Plan) -> String {
        var parts = [Texts.files(plan.files)]
        if plan.folders > 0 {
            parts.append(plan.folders == 1 ? "1 folder" : "\(Texts.count(plan.folders)) folders")
        }
        parts.append(Texts.size(plan.bytes))
        if plan.state == .ready, plan.bytesToDo < plan.bytes {
            parts.append("\(Texts.size(plan.bytesToDo)) to transfer")
        }
        return parts.joined(separator: " · ")
    }

    private func room(on disk: Operations.Disk, for plan: Operations.Plan) -> String {
        let free = "\(Texts.size(disk.free)) free on “\(disk.name)”"
        return plan.fits ? free : "Not enough space: \(free), \(Texts.size(plan.bytesNeeded)) needed"
    }

    private var taken: some View {
        VStack(alignment: .leading, spacing: 8) {
            ConflictList(
                conflicts: model.conflicts, count: model.plan?.conflictCount ?? 0,
                open: model.plan?.openCount ?? 0, folder: model.folder, answer: model.answer,
                answerAll: model.answerAll, compare: model.compare)
            if model.plan?.hasTrash == false {
                Toggle(
                    "This disk has no Trash. Delete replaced files permanently.",
                    isOn: Binding(
                        get: { model.mayReplaceForGood },
                        set: { if $0 { model.allowReplacingForGood() } })
                )
                .toggleStyle(.checkbox).foregroundStyle(.orange)
            }
        }
    }
}

extension Operations.Answer {
    fileprivate var title: String {
        switch self {
        case .none: "Choose…"
        case .skip: "Skip"
        case .replace: "Replace"
        case .keepBoth: "Keep Both"
        case .merge: "Merge"
        case .replaceWhole: "Replace Whole Folder"
        }
    }
}

/// Names that are taken, each with both files and what will happen.
struct ConflictList: View {
    let conflicts: [Operations.Conflict]
    /// There can be more than are shown.
    let count: Int
    let open: Int
    let folder: String
    let answer: (Operations.Conflict, Operations.Answer) -> Void
    let answerAll: (Operations.Answer) -> Void
    var compare: ((Operations.Conflict) -> Void)?

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack {
                Text(heading).fontWeight(.medium)
                Spacer()
                Menu("Answer All") {
                    Button("Skip All") { answerAll(.skip) }
                    Button("Replace All") { answerAll(.replace) }
                    Button("Keep Both for All") { answerAll(.keepBoth) }
                }
                .fixedSize()
            }
            List(conflicts) { row($0) }
                .listStyle(.bordered(alternatesRowBackgrounds: true))
                .frame(height: min(CGFloat(conflicts.count) * 58 + 10, 300))
            if count > conflicts.count {
                Text("And \(Texts.count(count - conflicts.count)) more. “Answer All” is for them too.")
                    .font(.callout).foregroundStyle(.secondary)
            }
        }
    }

    private var heading: String {
        let names = count == 1 ? "One name is" : "\(Texts.count(count)) names are"
        if open == 0 { return "\(names) already taken, all answered" }
        return count == 1 ? "\(names) already taken" : "\(names) already taken, \(Texts.count(open)) open"
    }

    private func row(_ conflict: Operations.Conflict) -> some View {
        HStack(spacing: 10) {
            Image(systemName: conflict.from.isFolder ? "folder" : "doc")
                .foregroundStyle(.secondary).frame(width: 18)
            VStack(alignment: .leading, spacing: 1) {
                Text(inside(of: folder, conflict.target) ?? nameOf(conflict.target))
                    .lineLimit(1).truncationMode(.middle)
                Text("New: \(about(conflict.from))\(difference(conflict))")
                Text("There: \(about(conflict.to))")
            }
            .font(.callout)
            Spacer(minLength: 8)
            if let compare, conflict.relation != .identical, !conflict.from.isFolder, !conflict.to.isFolder {
                contents(conflict, compare)
            }
            Picker(
                "What to do",
                selection: Binding(get: { conflict.answer }, set: { answer(conflict, $0) })
            ) {
                if conflict.answer == .none { Text("Choose…").tag(Operations.Answer.none) }
                ForEach(Self.answers.filter(conflict.fits), id: \.self) { Text($0.title).tag($0) }
            }
            .labelsHidden().frame(width: 150)
        }
        .help(conflict.source)
        .frame(height: 50)
    }

    private static let answers: [Operations.Answer] = [
        .skip, .replace, .keepBoth, .merge, .replaceWhole,
    ]

    @ViewBuilder private func contents(
        _ conflict: Operations.Conflict, _ compare: @escaping (Operations.Conflict) -> Void
    ) -> some View {
        switch conflict.contents {
        case .unknown: Button("Compare") { compare(conflict) }.controlSize(.small)
        case .comparing: ProgressView().controlSize(.small)
        case .same: Text("Same contents").font(.callout).foregroundStyle(.secondary)
        case .different: Text("Different contents").font(.callout).foregroundStyle(.secondary)
        case .unreadable: Text("Cannot be read").font(.callout).foregroundStyle(.red)
        }
    }

    private func about(_ side: Operations.Side) -> String {
        let date = side.modified.formatted(date: .abbreviated, time: .shortened)
        return side.isFolder ? "folder, \(date)" : "\(Texts.size(side.size)), \(date)"
    }

    private func difference(_ conflict: Operations.Conflict) -> String {
        switch conflict.relation {
        case .sourceNewer: " (newer)"
        case .sourceOlder: " (older)"
        case .identical: " (the same)"
        case .sameItem: " (this very file)"
        default: ""
        }
    }
}

/// The questions of a job that has begun already.
struct QuestionsSheet: View {
    let operations: Operations
    let job: Operations.JobID
    let done: () -> Void

    var body: some View {
        let now = operations.jobs.first { $0.id == job }
        VStack(alignment: .leading, spacing: 14) {
            Text(now.map(Texts.title(of:)) ?? "").font(.headline)
            ConflictList(
                conflicts: now?.questions ?? [], count: now?.questions.count ?? 0,
                open: now?.questions.count ?? 0, folder: now?.folder ?? "/",
                answer: { operations.answer(job, question: $0.id, $1) },
                answerAll: { answer in
                    if answer == .replace { operations.answerAll(job, .merge) }
                    operations.answerAll(job, answer)
                })
            HStack {
                Spacer()
                Button("Later", action: done).keyboardShortcut(.cancelAction)
            }
        }
        .padding(20)
        .frame(width: 660)
        .onChange(of: now?.questions.isEmpty ?? true) { _, isEmpty in
            if isEmpty { done() }
        }
    }
}
