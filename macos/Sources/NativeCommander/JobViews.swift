import SwiftUI

/// What the bar at the bottom of the window is about. It is there only while there is something to say.
@MainActor
@Observable
final class JobBarModel {
    let operations: Operations
    /// Something has worked, and perhaps it can be undone. Or it only says why nothing happens. It goes away
    /// by itself.
    struct Notice {
        let text: String
        var symbol = "checkmark.circle.fill"
        var button = "Undo"
        var undo: (@MainActor () -> Void)?
    }
    private(set) var notice: Notice?
    var isListOpen = false
    @ObservationIgnored private var later: Task<Void, Never>?
    @ObservationIgnored var onChange: () -> Void = {}

    init(_ operations: Operations) { self.operations = operations }

    /// The job that is worth a line: one that waits for an answer, then one that works, then trouble.
    var job: Operations.Job? {
        let jobs = operations.jobs
        return jobs.first { $0.state == .needsAnswer } ?? jobs.first { $0.state == .interrupted }
            ?? jobs.first(where: \.isActive) ?? jobs.last { $0.state == .doneWithFailures }
            ?? jobs.last { $0.state == .cancelled } ?? jobs.last { !$0.notes.isEmpty }
    }
    var others: Int { operations.jobs.count { $0.isActive } - (job?.isActive == true ? 1 : 0) }
    var isUseful: Bool { job != nil || notice != nil }

    /// Not about something that is done.
    func say(_ text: String) { show(Notice(text: text, symbol: "info.circle")) }

    func show(_ notice: Notice) {
        self.notice = notice
        later?.cancel()
        later = Task { [weak self] in
            try? await Task.sleep(for: .seconds(5))
            if !Task.isCancelled { self?.forgetNotice() }
        }
        onChange()
    }

    func forgetNotice() {
        later?.cancel()
        notice = nil
        onChange()
    }
}

/// What the views of the jobs want from the window.
@MainActor
struct JobActions {
    var answer: (Operations.JobID) -> Void
    var reveal: (Operations.Job) -> Void
    var remove: ([String]) -> Void
    /// Asks for the password of an archive that a job could not read.
    var unlock: (Operations.JobID, String) -> Void
}

struct JobBar: View {
    @Bindable var model: JobBarModel
    let actions: JobActions

    static let height: CGFloat = 40

    var body: some View {
        HStack(spacing: 10) {
            if let job = model.job {
                line(job)
            } else if let notice = model.notice {
                Image(systemName: notice.symbol)
                    .foregroundStyle(notice.symbol.hasPrefix("checkmark") ? Color.green : .secondary)
                Text(notice.text).lineLimit(1).truncationMode(.middle)
                Spacer()
                if let undo = notice.undo {
                    Button(notice.button) {
                        undo()
                        model.forgetNotice()
                    }
                }
            }
        }
        .controlSize(.small)
        .padding(.horizontal, 12)
        .frame(maxWidth: .infinity, minHeight: Self.height, maxHeight: Self.height)
        .contentShape(Rectangle())
        .onTapGesture { model.isListOpen.toggle() }
        .popover(isPresented: $model.isListOpen, arrowEdge: .top) {
            JobList(operations: model.operations, actions: actions)
        }
        .accessibilityElement(children: .contain)
        .accessibilityLabel("Jobs")
    }

    @ViewBuilder private func line(_ job: Operations.Job) -> some View {
        if job.isActive {
            ProgressView(value: job.share).progressViewStyle(.linear).frame(width: 140)
        } else {
            Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(.orange)
        }
        VStack(alignment: .leading, spacing: 0) {
            Text(Texts.title(of: job)).lineLimit(1).truncationMode(.middle)
            Text(Texts.progress(of: job)).font(.caption).foregroundStyle(.secondary).lineLimit(1)
                .monospacedDigit()
        }
        Spacer()
        if model.others > 0 {
            Text("\(model.others) more").font(.caption).foregroundStyle(.secondary)
        }
        JobButtons(job: job, operations: model.operations, actions: actions, isShort: true)
        Button {
            model.isListOpen.toggle()
        } label: {
            Image(systemName: "list.bullet")
        }
        .help("Show all jobs")
        .accessibilityLabel("Show all jobs")
    }
}

private struct JobButtons: View {
    let job: Operations.Job
    let operations: Operations
    let actions: JobActions
    let isShort: Bool

    var body: some View {
        switch job.state {
        case .needsAnswer:
            Button("Answer…") { actions.answer(job.id) }.buttonStyle(.borderedProminent)
        case .waiting:
            Button("Start Now") { operations.startNow(job.id) }
        case .running:
            Button("Pause") { operations.pause(job.id) }
        case .away:
            Button("Try Now") { operations.resume(job.id) }.buttonStyle(.borderedProminent)
        case .paused, .interrupted:
            Button("Resume") { operations.resume(job.id) }.buttonStyle(.borderedProminent)
        case .doneWithFailures:
            let withoutTrash = job.failures.filter { $0.kind == .noTrash }.map(\.path)
            if !withoutTrash.isEmpty {
                Button("Delete Permanently…") { actions.remove(withoutTrash) }
            } else if let locked = job.failures.first(where: { $0.kind == .locked }), job.canRetry {
                Button("Enter Password…") { actions.unlock(job.id, locked.path) }
            } else if job.canRetry {
                Button("Retry Failed") { operations.retryFailed(job.id) }
            }
        case .finishing, .done, .cancelled:
            EmptyView()
        }
        if job.isActive {
            Button("Stop") { operations.cancel(job) }
        } else if job.state == .interrupted {
            Button("Clean Up") { operations.cancel(job) }
                .help("Removes unfinished files. What is complete stays.")
        } else {
            if !isShort, !job.created.isEmpty { Button("Show") { actions.reveal(job) } }
            Button("Remove") { operations.dismiss(job.id) }.help("Takes this job out of the list")
        }
    }
}

/// All jobs, the newest first: what they do, how far they are, and what did not work.
struct JobList: View {
    let operations: Operations
    let actions: JobActions

    var body: some View {
        ScrollView {
            LazyVStack(alignment: .leading, spacing: 0) {
                if operations.jobs.isEmpty {
                    Text("No Jobs").foregroundStyle(.secondary).frame(maxWidth: .infinity).padding(30)
                }
                ForEach(operations.jobs.reversed()) { job in
                    JobCard(job: job, operations: operations, actions: actions)
                    Divider()
                }
            }
        }
        .frame(width: 440)
        .frame(maxHeight: 420)
        .fixedSize(horizontal: false, vertical: true)
    }
}

private struct JobCard: View {
    let job: Operations.Job
    let operations: Operations
    let actions: JobActions
    @State private var isReportOpen = false

    var body: some View {
        VStack(alignment: .leading, spacing: 5) {
            Text(Texts.title(of: job)).fontWeight(.medium).lineLimit(1).truncationMode(.middle)
            if job.isActive {
                let speeds = operations.speeds(of: job.id)
                if speeds.count > 1, let share = job.share {
                    SpeedCurve(speeds: speeds, share: share).frame(height: 36)
                } else {
                    ProgressView(value: job.share).progressViewStyle(.linear)
                }
            }
            Text(Texts.progress(of: job)).font(.callout).foregroundStyle(.secondary).monospacedDigit()
            if job.isActive, !job.current.isEmpty {
                Text(shortPath(job.current)).font(.caption).foregroundStyle(.tertiary)
                    .lineLimit(1).truncationMode(.middle)
            }
            if !job.failures.isEmpty || !job.notes.isEmpty {
                DisclosureGroup("Report", isExpanded: $isReportOpen) {
                    VStack(alignment: .leading, spacing: 3) {
                        ForEach(job.failures) { failure in
                            Text("\(shortPath(failure.path)): \(failure.reason)")
                        }
                        ForEach(job.notes, id: \.self) { Text($0) }
                    }
                    .font(.caption).textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
                }
                .font(.callout)
            }
            HStack {
                Spacer()
                JobButtons(job: job, operations: operations, actions: actions, isShort: false)
            }
            .controlSize(.small)
        }
        .padding(12)
    }
}
