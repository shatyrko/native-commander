import AppKit
import SwiftUI

/// Who may do what with some files and folders. Only what a person changes here is changed.
@MainActor
@Observable
final class PermissionsModel {
    struct About: Sendable {
        var paths: [String]
        var modes = Operations.Modes()
        /// Only of a single file.
        var user = ""
        var group = ""
        /// The person chose this link, which leads to the file.
        var link: String?

        /// Asks the disk.
        static func read(_ paths: [String]) async -> About {
            var about = About(paths: paths)
            if paths.count == 1 {
                let facts = await FileFacts.read(paths[0])
                (about.user, about.group) = (facts.user, facts.group)
                // Whoever chooses one link means the file, which is also what the inspector tells about.
                if facts.exists, facts.leadsTo != nil, let real = realpath(paths[0], nil) {
                    about.link = paths[0]
                    about.paths = [String(cString: real)]
                    free(real)
                }
            }
            let asked = about.paths
            about.modes = await Paths.inBackground { Operations.modes(of: asked) } ?? Operations.Modes()
            return about
        }
    }

    let about: About
    private let operations: Operations
    /// The bits that are set, and those that only some of the files have.
    private(set) var on: UInt32
    private(set) var mixed: UInt32
    private(set) var number = ""
    var isInside = false
    /// Why the core has refused it.
    private(set) var refusal = ""
    /// The person typed a number, so everything is meant.
    private var isExact = false
    private var isHalfTyped = false
    @ObservationIgnored var onEnd: () -> Void = {}

    /// Reading, writing and running, of everybody.
    private static let usualBits: UInt32 = 0o777
    private static let allBits: UInt32 = 0o7777
    /// To look into a folder and to open it.
    private static let openBits: UInt32 = 0o500

    init(_ operations: Operations, _ about: About) {
        (self.operations, self.about) = (operations, about)
        on = about.modes.all
        mixed = about.modes.any & ~about.modes.all
        number = Self.number(on, mixed)
    }

    private static func number(_ mode: UInt32, _ mixed: UInt32) -> String {
        guard mixed == 0 else { return "" }
        let text = String(mode, radix: 8)
        let length = mode > usualBits ? 4 : 3
        return String(repeating: "0", count: max(0, length - text.count)) + text
    }

    /// The rows are the owner, the group and the others; the columns are read, write, run and special.
    static func bit(row: Int, column: Int) -> UInt32 {
        column == 3 ? 0o4000 >> UInt32(row) : (4 >> UInt32(column)) << UInt32(6 - 3 * row)
    }

    /// On, off, and as it was where the files are not alike.
    func toggle(_ bit: UInt32) {
        if mixed & bit != 0 {
            mixed &= ~bit
            on |= bit
        } else if on & bit != 0 {
            on &= ~bit
        } else if about.modes.any & ~about.modes.all & bit != 0 {
            mixed |= bit
        } else {
            on |= bit
        }
        isHalfTyped = false
        number = Self.number(on, mixed)
    }

    func type(_ text: String) {
        number = String(text.filter { ("0"..."7").contains($0) }.prefix(4))
        // With two digits nobody knows yet what is meant.
        isHalfTyped = number.count < 3
        guard !isHalfTyped, let mode = UInt32(number, radix: 8) else { return }
        isExact = true
        (on, mixed) = (mode, 0)
    }

    /// Only the boxes that are not as they were. With "everything in the folder" and no change, the folder
    /// is the model for what is in it.
    var change: Operations.ModeChange {
        let modes = about.modes
        let known = ~mixed
        var meant = known & ((on ^ modes.all) | (modes.any & ~modes.all)) & Self.allBits
        let isInside = isInside && modes.folders > 0
        if isExact {
            meant = known & Self.allBits
        } else if isInside, meant == 0 {
            meant = known & Self.usualBits
        }
        return Operations.ModeChange(give: on & meant, take: ~on & meant, isInside: isInside)
    }

    private var isSame: Bool {
        let change = change
        return about.modes.all & change.give == change.give && about.modes.any & change.take == 0
    }

    var canGo: Bool { !isHalfTyped && (change.isInside || !isSame) }

    // MARK: Words

    var what: String {
        let modes = about.modes
        if modes.files + modes.folders == 1, about.paths.count == 1 {
            let name = "“\(nameOf(about.paths[0]))”"
            return about.link.map { "\(name), where the link “\(nameOf($0))” leads" } ?? name
        }
        var parts: [String] = []
        if modes.files > 0 { parts.append(Texts.files(modes.files)) }
        if modes.folders > 0 {
            parts.append(modes.folders == 1 ? "1 folder" : "\(Texts.count(modes.folders)) folders")
        }
        let text = parts.joined(separator: " and ")
        return switch modes.links {
        case 0: text
        case 1: text + ". A link has no permissions of its own and is left out."
        default: text + ". \(Texts.count(modes.links)) links have no permissions of their own and are left out."
        }
    }

    var thirdColumn: String {
        about.modes.folders == 0 ? "Run" : about.modes.files == 0 ? "Go in" : "Run / go in"
    }

    var letters: String { mixed == 0 ? FileFacts.letters(on) : "" }

    var result: String {
        let change = change
        if change.isInside, !isExact, isSame { return "Everything in there gets the same permissions." }
        if canGo, change.give | change.take != Self.allBits, mixed != 0 || change.isInside {
            return "Only what you change here is changed. Everything else stays as it is."
        }
        return ""
    }

    var problem: String {
        let modes = about.modes
        if !refusal.isEmpty { return refusal }
        if modes.foreign > 0 {
            return modes.files + modes.folders == 1
                ? "It belongs to somebody else. Only an administrator can change it."
                : "\(Texts.count(modes.foreign)) of them belong to somebody else. Only an administrator can change those."
        }
        if modes.folders > 0, change.take & Self.openBits != 0 {
            return "Afterwards you cannot look into the folder any more. Undo opens it again."
        }
        return ""
    }

    /// What a box means, for the files and for the folders that are here.
    func meaning(of bit: UInt32) -> String {
        let (file, folder) = (Self.meaning(of: bit, isFolder: false), Self.meaning(of: bit, isFolder: true))
        if about.modes.files > 0, about.modes.folders > 0 { return "Files: \(file) Folders: \(folder)" }
        return about.modes.folders > 0 ? folder : file
    }

    private static func meaning(of bit: UInt32, isFolder: Bool) -> String {
        switch bit {
        case 0o4000:
            return isFolder
                ? "Means nothing for a folder." : "It runs with the rights of its owner, whoever starts it."
        case 0o2000:
            // In a folder of macOS this is always so.
            return isFolder
                ? "Means nothing for a folder." : "It runs with the rights of its group, whoever starts it."
        case 0o1000:
            return isFolder
                ? "What is in it can only be deleted by its own owner." : "Means nothing for a file."
        default: break
        }
        let who = bit & 0o700 != 0 ? "The owner" : bit & 0o070 != 0 ? "Members of the group" : "All others"
        if bit & 0o444 != 0 { return isFolder ? "\(who) can see the names in it." : "\(who) can read it." }
        if bit & 0o222 != 0 {
            return isFolder ? "\(who) can create, rename and delete files in it." : "\(who) can change it."
        }
        return isFolder ? "\(who) can go into it." : "\(who) can run it as a program."
    }

    func go() {
        guard canGo else { return }
        if let refused = operations.changeModes(about.paths, change) {
            refusal = refused
        } else {
            onEnd()
        }
    }
}

struct PermissionsSheet: View {
    @Bindable var model: PermissionsModel
    @State private var meaning = ""
    @FocusState private var isNumberFocused: Bool

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            VStack(alignment: .leading, spacing: 3) {
                Text("Permissions").font(.headline)
                Text(model.what).foregroundStyle(.secondary).lineLimit(3).truncationMode(.middle)
            }
            boxes
            Text(meaning.isEmpty ? " " : meaning).font(.callout).foregroundStyle(.secondary)
            HStack(spacing: 10) {
                Text("As a number").foregroundStyle(.secondary)
                TextField("mixed", text: Binding(get: { model.number }, set: model.type))
                    .frame(width: 70).focused($isNumberFocused)
                Text(model.letters).monospaced().foregroundStyle(.secondary)
            }
            if model.about.modes.folders > 0 {
                Toggle(isOn: $model.isInside) {
                    Text(
                        model.about.modes.folders == 1
                            ? "Also for everything in the folder" : "Also for everything in the folders")
                    Text("Files in there do not become programs, and programs stay programs.")
                        .font(.callout).foregroundStyle(.secondary)
                }
                .toggleStyle(.checkbox)
            }
            if !model.result.isEmpty { Text(model.result).font(.callout).foregroundStyle(.secondary) }
            if !model.problem.isEmpty {
                Label(model.problem, systemImage: "exclamationmark.triangle")
                    .font(.callout).foregroundStyle(.orange)
            }
            HStack {
                Spacer()
                Button("Cancel") { model.onEnd() }.keyboardShortcut(.cancelAction)
                Button("Change") { model.go() }.keyboardShortcut(.defaultAction).disabled(!model.canGo)
            }
        }
        .fixedSize(horizontal: false, vertical: true)
        .padding(20)
        .frame(width: 500)
        .onAppear { isNumberFocused = true }
    }

    private var boxes: some View {
        let about = model.about
        let people = [("Owner", about.user), ("Group", about.group), ("Others", "")]
        let titles = ["Read", "Write", model.thirdColumn, "Special"]
        return Grid(horizontalSpacing: 18, verticalSpacing: 10) {
            GridRow {
                Text("")
                ForEach(titles, id: \.self) { Text($0).font(.callout).foregroundStyle(.secondary) }
            }
            ForEach(0..<3) { row in
                Divider()
                GridRow {
                    HStack(spacing: 6) {
                        Text(people[row].0)
                        Text(people[row].1).foregroundStyle(.secondary).lineLimit(1)
                    }
                    .frame(width: 170, alignment: .leading)
                    ForEach(0..<4) { column in
                        let bit = PermissionsModel.bit(row: row, column: column)
                        MixedBox(
                            state: model.mixed & bit != 0 ? .mixed : model.on & bit != 0 ? .on : .off,
                            title: "\(people[row].0): \(titles[column])", help: model.meaning(of: bit)
                        ) { model.toggle(bit) }
                        .fixedSize()
                        .onHover { meaning = $0 ? model.meaning(of: bit) : "" }
                    }
                }
            }
        }
    }
}

/// A box that can also say that the files are not alike. The one of SwiftUI cannot be told so.
private struct MixedBox: NSViewRepresentable {
    let state: NSControl.StateValue
    let title: String
    let help: String
    let toggle: @MainActor () -> Void

    @MainActor
    final class Target: NSObject {
        var toggle: @MainActor () -> Void = {}
        @objc func pressed(_ sender: NSButton) { toggle() }
    }

    func makeCoordinator() -> Target { Target() }

    func makeNSView(context: Context) -> NSButton {
        let box = NSButton(checkboxWithTitle: "", target: context.coordinator, action: #selector(Target.pressed(_:)))
        box.imagePosition = .imageOnly
        box.allowsMixedState = true
        return box
    }

    func updateNSView(_ box: NSButton, context: Context) {
        context.coordinator.toggle = toggle
        // The button has gone on to its own next state meanwhile.
        box.state = state
        box.toolTip = help
        box.setAccessibilityLabel(title)
    }
}

extension MainWindowController {
    /// Reads the permissions first, which a slow disk may take a moment for.
    func askForPermissions(_ paths: [String]) {
        guard !paths.isEmpty else { return }
        Task { [weak self] in
            let about = await PermissionsModel.About.read(paths)
            guard let self, window?.attachedSheet == nil, isStarted else { return }
            guard about.modes.files + about.modes.folders > 0 else {
                let isLink = about.modes.links > 0
                return showProblem(
                    "No Permissions to Change",
                    isLink ? "Links have no permissions of their own." : "It is not there any more.")
            }
            let model = PermissionsModel(operations, about)
            permissions = model
            let sheet = present(PermissionsSheet(model: model))
            model.onEnd = { [weak self, weak sheet] in
                sheet?.end()
                self?.permissions = nil
                self?.active.takeKeys()
            }
        }
    }
}
