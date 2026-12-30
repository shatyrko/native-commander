import AppKit
import SwiftUI

/// Everything that was done with files, day by day. Each step can be undone, not only the last one.
@MainActor
@Observable
final class HistoryModel {
    struct Day: Identifiable {
        let id: Date
        let title: String
        fileprivate(set) var steps: [Operations.Step]
    }

    let operations: Operations
    var filter = "" { didSet { if filter != oldValue { arrange() } } }
    var chosen: UInt64?
    private(set) var days: [Day] = []
    private(set) var isEmpty = true
    @ObservationIgnored private var steps: [Operations.Step] = []
    /// The folder of a step and the name of its first file there.
    @ObservationIgnored var onOpen: (String, String) -> Void = { _, _ in }

    init(_ operations: Operations) {
        self.operations = operations
        look()
    }

    /// Reads the steps again; the chosen one stays the chosen one.
    func look() {
        steps = operations.steps()
        arrange()
    }

    private func arrange() {
        let calendar = Calendar.current
        var days: [Day] = []
        for step in steps where filter.isEmpty || fits(step) {
            let day = calendar.startOfDay(for: step.started)
            if days.last?.id != day { days.append(Day(id: day, title: Self.title(of: day), steps: [])) }
            days[days.count - 1].steps.append(step)
        }
        self.days = days
        isEmpty = steps.isEmpty
        if chosenStep == nil { chosen = days.first?.steps.first?.id }
    }

    private func fits(_ step: Operations.Step) -> Bool {
        [Texts.title(of: step), Self.place(of: step)].contains { $0.localizedCaseInsensitiveContains(filter) }
    }

    var chosenStep: Operations.Step? { chosen.flatMap(step) }

    func step(_ id: UInt64) -> Operations.Step? {
        for day in days {
            if let step = day.steps.first(where: { $0.id == id }) { return step }
        }
        return nil
    }

    static func title(of day: Date) -> String {
        if Calendar.current.isDateInToday(day) { return "Today" }
        if Calendar.current.isDateInYesterday(day) { return "Yesterday" }
        return day.formatted(date: .complete, time: .omitted)
    }

    static func place(of step: Operations.Step) -> String {
        let from = step.from.isEmpty ? "" : shortPath(step.from)
        if step.to.isEmpty || step.to == step.from { return from }
        return from.isEmpty ? shortPath(step.to) : "\(from) → \(shortPath(step.to))"
    }

    func undo(_ step: Operations.Step) {
        guard step.state == .canUndo else { return }
        operations.undo(step)
        look()
    }

    func redo(_ step: Operations.Step) {
        guard step.state == .canRedo else { return }
        operations.redo(step)
        look()
    }

    /// Goes to where the first file of a step should be now.
    func open(_ step: Operations.Step) {
        let isThere = !step.to.isEmpty && step.state != .canRedo && step.state != .undone
        onOpen(
            isThere ? step.to : step.from,
            isThere && !step.newName.isEmpty ? step.newName : step.what.firstName)
    }
}

/// Undo and Redo of the menu bar mean the chosen step here, not the last one.
@MainActor
final class HistoryWindow: SideWindow {
    let model: HistoryModel

    init(_ model: HistoryModel) {
        self.model = model
        super.init(
            contentRect: NSRect(x: 0, y: 0, width: 680, height: 520),
            styleMask: [.titled, .closable, .resizable], backing: .buffered, defer: false)
        title = "History"
        isReleasedWhenClosed = false
        isRestorable = false
        let page = NSHostingView(rootView: HistoryPage(model: model))
        page.sizingOptions = []
        contentView = page
        contentMinSize = NSSize(width: 460, height: 260)
        center()
    }

    @objc func undo(_ sender: Any?) {
        if let step = model.chosenStep { model.undo(step) }
    }

    @objc func redo(_ sender: Any?) {
        if let step = model.chosenStep { model.redo(step) }
    }

    override func validateMenuItem(_ item: NSMenuItem) -> Bool {
        switch item.action {
        case #selector(undo(_:)):
            item.title = "Undo Selected Step"
            return model.chosenStep?.state == .canUndo
        case #selector(redo(_:)):
            item.title = "Redo Selected Step"
            return model.chosenStep?.state == .canRedo
        default:
            return super.validateMenuItem(item)
        }
    }
}

private struct HistoryPage: View {
    @Bindable var model: HistoryModel
    @FocusState private var isListFocused: Bool

    var body: some View {
        VStack(spacing: 0) {
            TextField("Search names and folders", text: $model.filter)
                .textFieldStyle(.roundedBorder).padding(12)
                .onKeyPress(.downArrow) {
                    isListFocused = true
                    return .handled
                }
            Divider()
            if model.days.isEmpty {
                Text(model.isEmpty ? "Nothing has been done yet" : "Nothing fits")
                    .foregroundStyle(.secondary).frame(maxWidth: .infinity, maxHeight: .infinity)
            } else {
                list
            }
            Divider()
            Text("Any step can be undone, also an old one. What was changed since then stays as it is.")
                .font(.callout).foregroundStyle(.secondary)
                .frame(maxWidth: .infinity, alignment: .leading).padding(12)
        }
        .onChange(of: model.operations.changes) { model.look() }
        .onAppear { isListFocused = true }
    }

    private var list: some View {
        List(selection: $model.chosen) {
            ForEach(model.days) { day in
                Section(day.title) {
                    ForEach(day.steps) { StepRow(step: $0, model: model).tag($0.id) }
                }
            }
        }
        .focused($isListFocused)
        .contextMenu(forSelectionType: UInt64.self) { ids in
            if let step = ids.first.flatMap(model.step) {
                if step.state == .canUndo { Button("Undo") { model.undo(step) } }
                if step.state == .canRedo { Button("Redo") { model.redo(step) } }
                Button("Show Folder") { model.open(step) }
            }
        } primaryAction: { ids in
            if let step = ids.first.flatMap(model.step) { model.open(step) }
        }
    }
}

private struct StepRow: View {
    let step: Operations.Step
    let model: HistoryModel

    var body: some View {
        let isUndone = step.state == .canRedo || step.state == .undone
        HStack(spacing: 10) {
            Image(systemName: symbol).foregroundStyle(.secondary).frame(width: 20)
            VStack(alignment: .leading, spacing: 1) {
                Text(Texts.title(of: step)).foregroundStyle(isUndone ? .secondary : .primary)
                Text(HistoryModel.place(of: step)).font(.callout).foregroundStyle(.secondary)
            }
            .lineLimit(1).truncationMode(.middle)
            Spacer(minLength: 8)
            Text(step.started.formatted(date: .omitted, time: .shortened))
                .font(.callout).foregroundStyle(.secondary)
            switch step.state {
            case .canUndo: Button("Undo") { model.undo(step) }
            case .canRedo: Button("Redo") { model.redo(step) }
            case .undone: Text("Undone").foregroundStyle(.secondary)
            case .busy: ProgressView().controlSize(.small)
            case .final: Text("Cannot be undone").foregroundStyle(.secondary)
            }
        }
        .controlSize(.small)
        .padding(.vertical, 3)
    }

    private var symbol: String {
        switch step.what.kind {
        case .copy: "doc.on.doc"
        case .move: "arrow.right.doc.on.clipboard"
        case .trash, .delete: "trash"
        case .rename: "character.cursor.ibeam"
        case .makeFolder: "folder.badge.plus"
        case .makeFile, .writeFile: "doc.badge.plus"
        case .mode: "lock"
        case .unpack, .pack: "archivebox"
        case .undo: "arrow.uturn.backward"
        case .redo: "arrow.uturn.forward"
        }
    }
}

extension MainWindowController {
    func showHistory() {
        let window = historyWindow ?? HistoryWindow(HistoryModel(operations))
        historyWindow = window
        window.model.onOpen = { [weak self, weak window] folder, name in
            window?.close()
            self?.active.reveal(joined(folder, name))
            self?.active.takeKeys()
        }
        window.model.look()
        window.makeKeyAndOrderFront(nil)
    }
}
