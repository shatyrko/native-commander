import SwiftUI

/// Compares two folders and makes them alike, one way or both. Nothing happens before the person has seen what
/// will happen.
@MainActor
@Observable
final class ComparisonModel: SheetModel {
    let left: String
    let right: String
    var course: Comparison.Course { didSet { if course != oldValue { arrange() } } }
    var isMirror = false { didSet { if isMirror != oldValue { arrange() } } }
    var readsContents = false { didSet { if readsContents != oldValue { compare() } } }
    var without = "" { didSet { if without != oldValue { compareLater() } } }
    private(set) var comparison: Comparison
    /// Which differences are shown. Everything but what is the same.
    private(set) var mask = ~Comparison.Difference.same.bit
    private(set) var isPreparing = false
    /// The person has read that something is replaced for good.
    private(set) var isAgreed = false

    @ObservationIgnored private let operations: Operations
    @ObservationIgnored private let check: Operations.Check
    @ObservationIgnored private var plans: [(to: Comparison.Hand, id: Operations.PlanID)] = []
    @ObservationIgnored private var version: UInt64 = 0
    @ObservationIgnored private var later: Task<Void, Never>?
    @ObservationIgnored var onClose: @MainActor () -> Void = {}
    @ObservationIgnored var onProblem: @MainActor (String, String) -> Void = { _, _ in }
    /// Files have changed after they were compared: this plan needs answers for what goes to the folder.
    @ObservationIgnored var onConflicts: @MainActor (Operations.PlanID, String) -> Void = { _, _ in }
    @ObservationIgnored var onShow: @MainActor (Comparison.Hand, String) -> Void = { _, _ in }

    /// `toRight` is what it suggests at first: from the pane that has the keys to the other one.
    init(_ operations: Operations, _ check: Operations.Check, left: String, right: String, toRight: Bool) {
        (self.operations, self.check, self.left, self.right) = (operations, check, left, right)
        let course = toRight ? Comparison.Course.toRight : .toLeft
        self.course = course
        comparison = Comparison(
            left, right, contents: false, without: "", mask: ~Comparison.Difference.same.bit, course,
            isMirror: false)
        listen()
    }

    var canMirror: Bool { course != .bothWays }
    private var mirrors: Bool { canMirror && isMirror }
    private func root(_ hand: Comparison.Hand) -> String { hand == .left ? left : right }

    /// Reads both folders again.
    private func compare() {
        later?.cancel()
        dropPlans()
        comparison = Comparison(
            left, right, contents: readsContents, without: without.trimmingCharacters(in: .whitespaces),
            mask: mask, course, isMirror: mirrors)
        listen()
    }

    private func listen() {
        version = 0
        comparison.onChange = { [weak self] in
            guard let self, comparison.state.version != version else { return }
            version = comparison.state.version
            dropPlans()
        }
    }

    private func compareLater() {
        later?.cancel()
        later = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(500))
            if !Task.isCancelled { self?.compare() }
        }
    }

    private func arrange() { comparison.arrange(course, isMirror: mirrors) }

    func shows(_ difference: Comparison.Difference) -> Bool { mask & difference.bit != 0 }

    func show(_ difference: Comparison.Difference, _ isShown: Bool) {
        mask = isShown ? mask | difference.bit : mask & ~difference.bit
        comparison.show(mask)
    }

    func show(_ hand: Comparison.Hand, _ below: String) {
        close()
        onShow(hand, joined(root(hand), below))
    }

    // MARK: What it says

    /// Instead of lines.
    var message: String {
        let state = comparison.state
        if !comparison.problem.isEmpty { return comparison.problem }
        if !state.isMatched { return "Reading… \(Texts.files(state.files))" }
        guard state.differences.reduce(0, +) == state.count(.same) else { return "Nothing of what is shown" }
        return readsContents
            ? "Both folders are the same" : "Both folders are the same, by names, sizes and dates"
    }

    private var copied: Comparison.Tally {
        comparison.state.wish(.toRight) + comparison.state.wish(.toLeft)
    }
    private var deleted: Comparison.Tally {
        comparison.state.wish(.deleteLeft) + comparison.state.wish(.deleteRight)
    }

    var summary: String {
        let state = comparison.state
        var parts: [String] = []
        if state.isMatched, state.isRunning {
            parts.append("Reading the contents, \(Int((state.read * 100).rounded())) %")
        }
        let signs: [(Comparison.Wish, String)] = [
            (.toRight, "→ "), (.toLeft, "← "), (.deleteLeft, "Delete on the left: "),
            (.deleteRight, "Delete on the right: "),
        ]
        for (wish, sign) in signs where state.wish(wish).lines > 0 {
            let sum = state.wish(wish)
            parts.append("\(sign)\(Texts.files(sum.files)), \(Texts.size(sum.bytes))")
        }
        return parts.isEmpty ? "Nothing will be copied" : parts.joined(separator: "      ")
    }

    var button: String {
        // Empty folders and links have no files that could be counted.
        func number(_ sum: Comparison.Tally) -> UInt64 { sum.files > 0 ? sum.files : sum.lines }
        func files(_ sum: Comparison.Tally) -> String {
            number(sum) == 1 ? "1 File" : "\(Texts.count(number(sum))) Files"
        }
        if copied.lines == 0, deleted.lines == 0 { return "Copy" }
        if deleted.lines == 0 { return "Copy \(files(copied))" }
        if copied.lines == 0 { return "Delete \(files(deleted))" }
        return "Copy \(files(copied)), Delete \(Texts.count(number(deleted)))"
    }

    var isPossible: Bool {
        !isPreparing && !comparison.state.isRunning && copied.lines + deleted.lines > 0
    }

    var warning: String {
        if isAgreed {
            return "This disk has no Trash: replaced files are deleted permanently. Press the button once more "
                + "to go on."
        }
        let lost = comparison.state.newerLost
        if lost == 0 { return "" }
        return lost == 1
            ? "1 newer file will be replaced by an older one."
            : "\(Texts.count(lost)) newer files will be replaced by older ones."
    }

    // MARK: From wishes to jobs

    private func dropPlans() {
        plans.forEach { operations.drop($0.id) }
        plans = []
        if isPreparing { isPreparing = false }
        if isAgreed { isAgreed = false }
    }

    /// First plans for both sides. Nothing starts before both of them are possible.
    func prepare() {
        guard isPossible else { return }
        if isAgreed {
            plans.forEach { operations.allowReplacingForGood($0.id) }
            isPreparing = true
            return lookAtPlans()
        }
        dropPlans()
        for (hand, wish) in [(Comparison.Hand.right, Comparison.Wish.toRight), (.left, .toLeft)]
        where comparison.state.wish(wish).lines > 0 {
            var problem = ""
            let plan = comparison.plan(operations, to: hand, check, problem: &problem)
            guard plan != 0 else { return fail(problem) }
            plans.append((hand, plan))
        }
        isPreparing = true
        lookAtPlans()
    }

    private func fail(_ problem: String) {
        dropPlans()
        onProblem("This Is Not Possible", problem)
    }

    /// Something about a plan may have changed.
    func lookAtPlans() {
        guard isPreparing else { return }
        let now = plans.map { (to: $0.to, id: $0.id, plan: operations.plan($0.id)) }
        var isForGood = false
        for one in now {
            guard let plan = one.plan else { return fail("The plan is lost. Compare once more.") }
            switch plan.state {
            case .counting: return
            case .failed: return fail(plan.failure)
            case .ready: break
            }
            if !plan.fits { return fail("There is not enough space on the disk.") }
            isForGood = isForGood || (plan.conflictCount > 0 && !plan.hasTrash)
        }
        if isForGood, !isAgreed {
            (isPreparing, isAgreed) = (false, true)
            return
        }
        if let open = now.first(where: { $0.plan?.openCount ?? 0 > 0 }) {
            isPreparing = false
            onConflicts(open.id, root(open.to))
            return
        }
        go()
    }

    /// The answers are given, or the person wants to go back.
    func answered(_ goesOn: Bool) {
        guard goesOn else { return dropPlans() }
        isPreparing = true
        lookAtPlans()
    }

    private func go() {
        for plan in plans { _ = operations.start(plan.id) }
        plans = []
        isPreparing = false
        for hand in [Comparison.Hand.left, .right] {
            let unwanted = comparison.unwanted(hand)
            if !unwanted.isEmpty { operations.trash(unwanted) }
        }
        close()
    }

    func close() {
        later?.cancel()
        dropPlans()
        onClose()
    }
}

struct ComparisonSheet: View {
    @Bindable var model: ComparisonModel
    let size: CGSize

    /// What is most often of interest comes first, and what is the same last.
    private static let kinds: [(Comparison.Difference, String)] = [
        (.onlyLeft, "Only Left"), (.onlyRight, "Only Right"), (.leftNewer, "Newer Left"),
        (.rightNewer, "Newer Right"), (.different, "Different"), (.kinds, "File and Folder"),
        (.unreadable, "Unreadable"), (.same, "Same"),
    ]

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack(spacing: 14) {
                Picker("Direction", selection: $model.course) {
                    Text("To the Right").tag(Comparison.Course.toRight)
                    Text("Both Ways").tag(Comparison.Course.bothWays)
                    Text("To the Left").tag(Comparison.Course.toLeft)
                }
                .labelsHidden().pickerStyle(.segmented).fixedSize()
                Toggle("Mirror", isOn: $model.isMirror)
                    .disabled(!model.canMirror)
                    .help(
                        "One side becomes the same as the other: what exists only there goes to the Trash, "
                            + "and newer files are replaced too.")
                Toggle("Compare contents", isOn: $model.readsContents)
                    .help("Reads files of the same size. Otherwise size and date decide.")
                Spacer(minLength: 0)
                TextField("Leave out: node_modules; .*", text: $model.without).frame(width: 220)
            }
            .toggleStyle(.checkbox)
            HStack(spacing: 6) {
                ForEach(Self.kinds, id: \.0) { kind, title in
                    let count = model.comparison.state.count(kind)
                    if count > 0 {
                        Toggle(
                            "\(title)  \(Texts.count(count))",
                            isOn: Binding(get: { model.shows(kind) }, set: { model.show(kind, $0) }))
                    }
                }
            }
            .toggleStyle(.button).controlSize(.small)
            .frame(height: 20)
            ComparisonTable(model)
                .frame(height: size.height)
                .overlay {
                    if model.comparison.revision >= 0, model.comparison.count == 0 {
                        Text(model.message).foregroundStyle(.secondary)
                            .multilineTextAlignment(.center).padding()
                    }
                }
                .clipShape(RoundedRectangle(cornerRadius: 8))
                .overlay(RoundedRectangle(cornerRadius: 8).strokeBorder(.separator))
            Text(model.summary).foregroundStyle(.secondary)
            if !model.warning.isEmpty {
                Label(model.warning, systemImage: "exclamationmark.triangle").foregroundStyle(.orange)
                    .fixedSize(horizontal: false, vertical: true)
            }
            HStack {
                Text("← → copy   ⌫ delete   0 nothing   Space next")
                    .font(.callout).foregroundStyle(.tertiary)
                Spacer()
                Button("Cancel") { model.close() }.keyboardShortcut(.cancelAction)
                Button(model.button) { model.prepare() }.keyboardShortcut(.defaultAction)
                    .disabled(!model.isPossible)
            }
        }
        .padding(20)
        .frame(width: size.width)
    }
}

/// What to do with files that somebody has changed after they were compared.
struct PlanConflictsSheet: View {
    let operations: Operations
    let plan: Operations.PlanID
    let folder: String
    let end: @MainActor (Bool) -> Void

    var body: some View {
        // Asked again with every change of a plan.
        let isNew = operations.changes >= 0
        let now = isNew ? operations.plan(plan) : nil
        let count = now?.conflictCount ?? 0
        VStack(alignment: .leading, spacing: 14) {
            Text("Something Has Changed Meanwhile").font(.headline)
            ConflictList(
                conflicts: operations.conflicts(of: plan, count: min(count, CopyModel.mostShown)),
                count: count, open: now?.openCount ?? 0, folder: folder,
                answer: { conflict, answer in
                    guard let version = operations.plan(plan)?.version else { return }
                    operations.answer(plan, version: version, conflict: conflict.id, answer)
                },
                answerAll: { answer in
                    guard let version = operations.plan(plan)?.version else { return }
                    if answer == .replace { operations.answerAll(plan, version: version, .merge) }
                    operations.answerAll(plan, version: version, answer)
                })
            HStack {
                Spacer()
                Button("Back") { end(false) }.keyboardShortcut(.cancelAction)
                Button("Continue") { end(true) }.keyboardShortcut(.defaultAction)
                    .disabled(now?.openCount ?? 1 > 0)
            }
        }
        .padding(20)
        .frame(width: 660)
    }
}

extension MainWindowController {
    /// The folders of the two panes with everything in them. What is left is the pane that is before the other
    /// one on the screen.
    func compareFolders() {
        let (first, second) = (min(activeIndex, destinationIndex), max(activeIndex, destinationIndex))
        guard first != second, panes.indices.contains(second) else { return }
        let (left, right) = (panes[first].folder, panes[second].folder)
        if Archives.isInside(left) || Archives.isInside(right) {
            return bar.say("Folders in an archive cannot be compared. Extract them first")
        }
        if left == right {
            return bar.say("Both panes show the same folder. Open the other one beside it")
        }
        let model = ComparisonModel(
            operations, store.settings.checkCopies, left: left, right: right, toRight: activeIndex == first)
        let room = window?.frame.size ?? CGSize(width: 1100, height: 750)
        let size = CGSize(
            width: min(max(room.width - 60, 860), 1200), height: min(max(room.height - 330, 200), 600))
        open(ComparisonSheet(model: model, size: size), for: model)
        model.onProblem = { [weak self] title, text in self?.showProblem(title, text) }
        model.onShow = { [weak self] hand, path in
            guard let self else { return }
            activate(hand == .left ? first : second)
            active.reveal(path)
        }
        model.onConflicts = { [weak self, weak model] plan, folder in
            guard let self else { return }
            var sheet: SheetWindow?
            sheet = present(
                PlanConflictsSheet(operations: operations, plan: plan, folder: folder) { goesOn in
                    sheet?.end()
                    sheet = nil
                    model?.answered(goesOn)
                })
        }
    }
}
