import SwiftUI

/// Asks for the password of an archive and tries it.
@MainActor
@Observable
final class PasswordModel {
    enum End {
        case unlocked, skipped, cancelled
    }

    let archive: String
    /// The rest can be done without the password.
    let canSkip: Bool
    let skipTitle: String
    /// Nothing if the password fits, and otherwise the reason.
    private let attempt: @MainActor (String) async -> String?
    var password = ""
    private(set) var problem = ""
    private(set) var isChecking = false
    @ObservationIgnored private var isOver = false
    @ObservationIgnored var onEnd: (End) -> Void = { _ in }

    init(
        archive: String, canSkip: Bool, skipTitle: String = "Skip Locked Files",
        attempt: (@MainActor (String) async -> String?)? = nil
    ) {
        (self.archive, self.canSkip, self.skipTitle) = (archive, canSkip, skipTitle)
        self.attempt = attempt ?? { await Archives.unlock(archive, with: $0) }
    }

    /// Trying it can take a moment, because the smallest locked file is unpacked for it.
    func check() {
        guard !password.isEmpty, !isChecking else { return }
        isChecking = true
        Task {
            let answer = await attempt(password)
            isChecking = false
            problem = answer ?? ""
            // Whoever tries again types it from the beginning.
            if answer == nil { end(.unlocked) } else { password = "" }
        }
    }

    func end(_ how: End) {
        guard !isOver else { return }
        isOver = true
        onEnd(how)
    }
}

struct PasswordSheet: View {
    @Bindable var model: PasswordModel
    @FocusState private var hasKeys: Bool

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("“\(nameOf(model.archive))” Is Protected by a Password").font(.headline).lineLimit(1)
                .truncationMode(.middle)
            SecureField("Password", text: $model.password).focused($hasKeys).onSubmit { model.check() }
            if model.isChecking {
                Text("Checking…").font(.callout).foregroundStyle(.secondary)
            } else if !model.problem.isEmpty {
                Text(model.problem).font(.callout).foregroundStyle(.red)
            }
            HStack {
                if model.canSkip { Button(model.skipTitle) { model.end(.skipped) } }
                Spacer()
                Button("Cancel") { model.end(.cancelled) }.keyboardShortcut(.cancelAction)
                Button("Unlock") { model.check() }.keyboardShortcut(.defaultAction)
                    .disabled(model.password.isEmpty || model.isChecking)
            }
        }
        .padding(20)
        .frame(width: 420)
        .onAppear { hasKeys = true }
    }
}

/// Everything about a new archive: its name, where it goes, its kind, how small it gets and its password.
@MainActor
@Observable
final class PackModel {
    enum Format: UInt32, CaseIterable {
        case zip, sevenZip, tarGz, tarXz, tarZst, tar

        var title: String {
            switch self {
            case .zip: "ZIP"
            case .sevenZip: "7z"
            case .tarGz: "TAR.GZ"
            case .tarXz: "TAR.XZ"
            case .tarZst: "TAR.ZST"
            case .tar: "TAR"
            }
        }
        var ending: String { "." + title.lowercased() }
        var about: String {
            switch self {
            case .zip: "Opens on every computer. Can have a password."
            case .sevenZip: "Small, but slow to create."
            case .tarGz: "Usual on macOS and Linux. Keeps permissions."
            case .tarXz: "As small as 7z. Keeps permissions."
            case .tarZst: "Very fast and still small. Older programs cannot open it."
            case .tar: "One file for all, not made smaller."
            }
        }
    }

    enum Level: UInt32, CaseIterable {
        case fast, normal, smallest

        var title: String {
            switch self {
            case .fast: "Fast"
            case .normal: "Normal"
            case .smallest: "Smallest"
            }
        }
    }

    let sources: [String]
    let here: String
    /// The folder of the other pane; empty if there is none.
    let there: String
    var name: String
    var destination: String
    var format: Format
    var level: Level
    var password = ""
    var replaces = false
    var refusal = ""
    @ObservationIgnored let store: Store
    @ObservationIgnored let operations: Operations
    @ObservationIgnored var onEnd: (Operations.JobID, String) -> Void = { _, _ in }

    init(_ operations: Operations, _ store: Store, _ sources: [String], here: String, there: String) {
        (self.operations, self.store, self.sources, self.here, self.there) = (
            operations, store, sources, here, there
        )
        let settings = store.settings
        name = Operations.proposedName(sources)
        destination = shortPath(!there.isEmpty && settings.packToOther ? there : here)
        format = Format(rawValue: settings.packFormat) ?? .zip
        level = Level(rawValue: settings.packLevel) ?? .normal
    }

    var title: String {
        sources.count == 1 ? "Compress “\(nameOf(sources[0]))”" : "Compress \(Texts.items(sources.count))"
    }
    var folder: String { typedPath(destination, from: here) }

    var fileName: String {
        var name = name.trimmingCharacters(in: .whitespaces)
        // Whoever types the ending, too, does not want it twice.
        if name.lowercased().hasSuffix(format.ending) { name.removeLast(format.ending.count) }
        return name.isEmpty ? "" : name + format.ending
    }
    var isPossible: Bool { !fileName.isEmpty && !fileName.contains("/") }
    /// Said early.
    var isTaken: Bool {
        isPossible && FileManager.default.fileExists(atPath: joined(folder, fileName))
    }

    func go() {
        guard isPossible else { return }
        var problem = ""
        let job = operations.pack(
            sources, into: folder, name: fileName, password: format == .zip ? password : "",
            format: format.rawValue, level: level.rawValue, replace: replaces && isTaken,
            problem: &problem)
        refusal = problem
        guard job != 0 else { return }
        store.settings.packFormat = format.rawValue
        store.settings.packLevel = level.rawValue
        if !there.isEmpty { store.settings.packToOther = folder == there }
        onEnd(job, folder)
    }

    func cancel() { onEnd(0, "") }
}

struct PackSheet: View {
    @Bindable var model: PackModel
    @FocusState private var hasKeys: Bool

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text(model.title).font(.headline).lineLimit(1).truncationMode(.middle)
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 8, verticalSpacing: 10) {
                GridRow {
                    Text("Name").foregroundStyle(.secondary)
                    HStack {
                        TextField("Name", text: $model.name).focused($hasKeys)
                        Text(model.format.ending).foregroundStyle(.secondary)
                    }
                }
                GridRow {
                    Text("Save in").foregroundStyle(.secondary)
                    HStack {
                        TextField("Folder", text: $model.destination)
                        if !model.there.isEmpty, model.there != model.here {
                            Menu("Pane") {
                                Button("This Pane") { model.destination = shortPath(model.here) }
                                Button("Other Pane") { model.destination = shortPath(model.there) }
                            }
                            .fixedSize()
                        }
                    }
                }
                GridRow {
                    Text("Format").foregroundStyle(.secondary)
                    VStack(alignment: .leading, spacing: 4) {
                        Picker("Format", selection: $model.format) {
                            ForEach(PackModel.Format.allCases, id: \.self) { Text($0.title).tag($0) }
                        }
                        .labelsHidden().fixedSize()
                        Text(model.format.about).font(.callout).foregroundStyle(.secondary)
                    }
                }
                if model.format != .tar {
                    GridRow {
                        Text("Size").foregroundStyle(.secondary)
                        Picker("Size", selection: $model.level) {
                            ForEach(PackModel.Level.allCases, id: \.self) { Text($0.title).tag($0) }
                        }
                        .labelsHidden().pickerStyle(.segmented).fixedSize()
                    }
                }
                if model.format == .zip {
                    GridRow {
                        Text("Password").foregroundStyle(.secondary)
                        SecureField("None", text: $model.password)
                    }
                }
            }
            if !model.refusal.isEmpty {
                Label(model.refusal, systemImage: "xmark.octagon").foregroundStyle(.red)
            } else if model.isTaken {
                Toggle(
                    "“\(model.fileName)” is already there. Replace it, and move the old one to the Trash",
                    isOn: $model.replaces
                )
                .toggleStyle(.checkbox)
                if !model.replaces {
                    Text("The new archive gets another name.").font(.callout).foregroundStyle(.secondary)
                }
            }
            HStack {
                Spacer()
                Button("Cancel") { model.cancel() }.keyboardShortcut(.cancelAction)
                Button("Compress") { model.go() }.keyboardShortcut(.defaultAction)
                    .disabled(!model.isPossible)
            }
        }
        .padding(20)
        .frame(width: 520)
        .onAppear { hasKeys = true }
    }
}
