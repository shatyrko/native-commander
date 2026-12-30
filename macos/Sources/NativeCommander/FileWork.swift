import AppKit
import SwiftUI

/// The model of a sheet, which knows when the sheet has done its work.
@MainActor
protocol SheetModel: AnyObject {
    var onClose: @MainActor () -> Void { get set }
}

/// New files that somebody has made out of others.
enum NewFile {
    /// Bytes. The file systems of macOS allow no longer names.
    private static let longestName = 255

    /// Writes a new file with this name, or with a number behind it if the name is taken. Never touches a file
    /// that is there. Gives back its path, or an empty one and what went wrong. Takes as long as the disk.
    static func write(_ contents: Data, in folder: String, stem: String, ending: String, modified: Date? = nil)
        -> (path: String, problem: String)
    {
        for number in 1..<10_000 {
            let path = joined(folder, name(stem, ending, number))
            // Fails if there is anything with this name.
            let file = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0o666)
            if file < 0 {
                let code = errno
                if code == EEXIST { continue }
                return ("", String(cString: strerror(code)))
            }
            let handle = FileHandle(fileDescriptor: file, closeOnDealloc: true)
            do {
                try handle.write(contentsOf: contents)
                try handle.close()
            } catch {
                unlink(path)
                return ("", error.localizedDescription)
            }
            if let modified {
                try? FileManager.default.setAttributes([.modificationDate: modified], ofItemAtPath: path)
            }
            return (path, "")
        }
        return ("", "There are too many files with this name.")
    }

    /// "name (2).jpg". The first number is 2.
    static func name(_ stem: String, _ ending: String, _ number: Int) -> String {
        let end = (number > 1 ? " (\(number))" : "") + ending
        var start = stem
        while start.utf8.count + end.utf8.count > longestName, !start.isEmpty { start.removeLast() }
        return start + end
    }
}

/// Makes new files out of old ones in the background. What takes longer gets a sheet with a bar.
@MainActor
@Observable
final class FileWork: SheetModel {
    /// What became of one file.
    struct Made: Sendable {
        let source: String
        /// The new ones. Empty if it did not work.
        var files: [String] = []
        /// What was read, if that is what somebody wants.
        var text = ""
        /// Why it did not work. Empty if somebody has stopped it.
        var problem = ""
    }

    /// How far a single task has come, if it can say so.
    typealias Tell = @Sendable (_ done: Int, _ of: Int) -> Void

    struct Step: Sendable {
        let source: String
        /// Runs on another thread and must not touch the window.
        let run: @Sendable (Archives.GoOn, Tell) -> Made
    }

    let title: String
    let count: Int
    private(set) var done = 0
    private(set) var now = ""
    private(set) var part = (done: 0, of: 0)
    private(set) var made: [Made] = []
    private(set) var isOver = false
    @ObservationIgnored let goOn = Archives.GoOn()
    @ObservationIgnored var onClose: @MainActor () -> Void = {}
    @ObservationIgnored var onDone: @MainActor ([Made]) -> Void = { _ in }
    @ObservationIgnored private let steps: [Step]
    @ObservationIgnored private let atOnce: Int

    /// `atOnce` of the steps run next to each other.
    init(_ title: String, _ steps: [Step], atOnce: Int = 1) {
        (self.title, self.steps, self.atOnce, count) = (title, steps, max(1, atOnce), steps.count)
        now = steps.first.map { nameOf($0.source) } ?? ""
    }

    var share: Double {
        let inside = part.of > 0 ? Double(part.done) / Double(part.of) : 0
        return count == 0 ? 0 : min(1, (Double(done) + inside) / Double(count))
    }

    var detail: String {
        var parts: [String] = []
        if count > 1 { parts.append("\(Texts.count(min(done + 1, count))) of \(Texts.count(count))") }
        if part.of > 1 {
            parts.append("Page \(Texts.count(min(part.done + 1, part.of))) of \(Texts.count(part.of))")
        }
        return parts.joined(separator: " · ")
    }

    func start() {
        let (steps, goOn, places) = (steps, goOn, DispatchSemaphore(value: atOnce))
        let queue = DispatchQueue(label: "file work", qos: .userInitiated, attributes: .concurrent)
        queue.async {
            for (index, step) in steps.enumerated() {
                places.wait()
                queue.async {
                    var made = Made(source: step.source)
                    if goOn.goesOn {
                        made = step.run(goOn) { done, all in
                            Task { @MainActor [weak self] in self?.tell(index, done, all) }
                        }
                    }
                    let result = made
                    Task { @MainActor [weak self] in self?.take(result) }
                    // Not before, or the next step tells something while this one still counts.
                    places.signal()
                }
            }
        }
    }

    private func tell(_ index: Int, _ done: Int, _ all: Int) {
        guard atOnce == 1, index == self.done else { return }
        part = (done, all)
    }

    private func take(_ made: Made) {
        self.made.append(made)
        done += 1
        part = (0, 0)
        if steps.indices.contains(done) { now = nameOf(steps[done].source) }
        guard done == count else { return }
        isOver = true
        onClose()
        onDone(self.made)
    }

    func stop() { goOn.stop() }

    /// The work goes on without the sheet.
    func leave() {
        onClose()
        onClose = {}
    }
}

struct FileWorkSheet: View {
    let model: FileWork

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(model.title).font(.headline)
            Text(model.now).lineLimit(1).truncationMode(.middle)
            ProgressView(value: model.share)
            HStack {
                Text(model.detail).font(.callout).foregroundStyle(.secondary).monospacedDigit()
                Spacer()
                Button("Stop") { model.stop() }.keyboardShortcut(.cancelAction)
                Button("Go On in Background") { model.leave() }.keyboardShortcut(.defaultAction)
            }
        }
        .padding(20)
        .frame(width: 440)
    }
}

extension MainWindowController {
    /// Milliseconds. What is ready before that never shows a sheet.
    private static let slowWork = 400

    /// Shows a sheet until its model says that it is over. Tests find the model in `sheetModel`.
    @discardableResult
    func open(_ view: some View, for model: some SheetModel) -> SheetWindow {
        let sheet = present(view)
        sheetModel = model
        model.onClose = { [weak self, weak sheet, weak model] in
            sheet?.end()
            if let model, self?.sheetModel === model { self?.sheetModel = nil }
            if self?.window?.attachedSheet == nil { self?.active.takeKeys() }
        }
        return sheet
    }

    /// Does the work and then shows what was made and what was not.
    func run(_ work: FileWork, _ done: (@MainActor ([FileWork.Made]) -> Void)? = nil) {
        let before = active.table.cursorPath
        works.append(work)
        work.onDone = { [weak self, weak work] made in
            guard let self else { return }
            works.removeAll { $0 === work }
            // The next sheet can only come when this one has gone.
            DispatchQueue.main.async { [weak self] in
                self?.tellFailed(made)
                if let done { done(made) } else { self?.tellMade(made.flatMap(\.files), before: before) }
            }
        }
        work.start()
        Task { [weak self, weak work] in
            try? await Task.sleep(for: .milliseconds(Self.slowWork))
            guard let self, let work, !work.isOver, window?.attachedSheet == nil else { return }
            open(FileWorkSheet(model: work), for: work)
        }
    }

    private func tellFailed(_ made: [FileWork.Made]) {
        let failed = made.filter { !$0.problem.isEmpty }
        guard let first = failed.first else { return }
        let lines = failed.prefix(8).map { "“\(nameOf($0.source))”: \($0.problem)" }
        let rest = failed.count > lines.count ? ["and \(Texts.count(failed.count - lines.count)) more"] : []
        let who = failed.count == 1 ? "“\(nameOf(first.source))”" : Texts.files(failed.count)
        showProblem(
            "\(who) Did Not Work",
            failed.count == 1 ? first.problem : (lines + rest).joined(separator: "\n"))
    }

    /// Says that new files are there, and can take them away again.
    func tellMade(_ files: [String], before: String?) {
        guard let first = files.first else { return }
        // Not if the person has gone on to something else meanwhile.
        if active.folder == parentOf(first), active.table.cursorPath == before { active.expectCursor(first) }
        panes.forEach { $0.lookAgain() }
        let text = files.count == 1 ? "“\(nameOf(first))” is ready" : "\(Texts.files(files.count)) are ready"
        bar.show(JobBarModel.Notice(text: text, undo: { [weak self] in self?.operations.trash(files) }))
    }

    /// Where new files can go: beside the old ones, and into the other pane. In an archive nothing can be
    /// written.
    func placesForNew(_ files: [String]) -> (here: String, there: String)? {
        let here = active.archive.isEmpty ? files.first.map(parentOf) ?? active.folder : ""
        let there = isOnePane || other === active || !other.archive.isEmpty ? "" : other.folder
        if here.isEmpty, there.isEmpty {
            showProblem(
                "There Is No Place for the New Files",
                "Nothing can be written into an archive. Open a folder in the other pane.")
            return nil
        }
        return (here, there)
    }

    /// The selected files, without the folders among them.
    var chosenFiles: [String] {
        guard let listing = table.listing else { return [] }
        let files = listing.chosen.filter { listing.entry($0)?.isFolderLike == false }
        return files.map { joined(table.folder, listing.path(of: $0)) }
    }

    var hasChosenFiles: Bool {
        guard let listing = table.listing else { return false }
        return listing.chosen.contains { listing.entry($0)?.isFolderLike == false }
    }
}
