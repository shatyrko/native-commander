import AppKit
import QuickLookUI
import SwiftUI
import UniformTypeIdentifiers

/// What the inspector, the last column and the preview tell about: one file, several, or none.
@MainActor
@Observable
final class FileInfoModel {
    enum Shown: Equatable {
        case nothing
        case file(FileFacts)
        case words(String, [String], symbol: String)
    }

    /// Where that what is in the file can be read.
    enum Contents: Equatable {
        /// The file itself, or a copy of one that is in an archive.
        case at(String)
        case model(Model3D)
        case unpacking
        case locked
        case not(String)
    }

    private(set) var shown = Shown.nothing
    private(set) var contents = Contents.unpacking
    private(set) var digest: FolderDigest?
    /// Counts the same folder again. What was known stays on the screen until this one knows more.
    @ObservationIgnored private var next: FolderDigest?
    /// Of a folder, if somebody wants to see that.
    private(set) var brief: FolderBrief?
    @ObservationIgnored var isFolderDescribed = false
    /// Grows when the file was changed, so that its contents are shown again.
    private(set) var version = 0
    /// Whether what is in the file is shown too.
    var areContentsShown = true
    /// Somebody changes a text in the place where it is shown.
    var editor: TextEditor?
    @ObservationIgnored private(set) var path: String?
    @ObservationIgnored private var request = 0
    @ObservationIgnored private var takingOut: Archives.GoOn?
    /// Somebody wants to give the password of the archive in which this file is.
    @ObservationIgnored var onUnlock: (String) -> Void = { _ in }
    /// Somebody wants to change who may do what with this file.
    @ObservationIgnored var onPermissions: (String) -> Void = { _ in }
    /// A click on something that is in the folder.
    @ObservationIgnored var onWanted: (String) -> Void = { _ in }

    /// Bytes. Nobody wants to wait for a look at a larger file in an archive.
    private static let mostUnpacked: UInt64 = 512 << 20

    /// The file before it stays on the screen until this one was read.
    func show(_ path: String) {
        self.path = path
        request += 1
        let now = request
        Task { [weak self] in
            let facts = await FileFacts.read(path)
            guard self?.request == now else { return }
            let isDescribed = self?.isFolderDescribed == true && facts.isFolder && !facts.isPackage
            let brief = isDescribed ? await FolderBrief.read(path) : nil
            guard self?.request == now else { return }
            let new = self?.newDigest(facts)
            if isDescribed { await new?.settle() }
            guard let self, now == request else { return }
            present(facts, brief)
            if let new { take(new) }
        }
    }

    /// Nothing if there is nothing to count, or if that is being done.
    private func newDigest(_ facts: FileFacts) -> FolderDigest? {
        guard facts.exists, facts.isFolder, !facts.isPacked else { return nil }
        guard let digest, digest.folder == facts.path else { return FolderDigest(facts.path, .notFar) }
        return digest.isDone && next == nil ? FolderDigest(facts.path, digest.reach) : nil
    }

    private func take(_ new: FolderDigest) {
        guard let digest, digest.folder == new.folder, !new.isDone else {
            (digest, next) = (new, nil)
            return
        }
        next = new
        new.onProgress = { [weak self, weak new] in
            guard let self, let new, new.isDone, next === new else { return }
            self.digest = new
            next = nil
        }
    }

    /// A folder on a network is only counted when somebody asks for it.
    func countAnyway() {
        if let path { (digest, next) = (FolderDigest(path, .everywhere), nil) }
    }

    private func present(_ facts: FileFacts, _ brief: FolderBrief?) {
        if self.brief != brief { self.brief = brief }
        if case .file(let before) = shown, before.path == facts.path {
            // Of a file in an archive perhaps nobody wanted to see the contents, or there was no password.
            let isOpen = takingOut == nil && (contents == .locked || contents == .unpacking)
            if before == facts, !isOpen { return }
            if before.modified != facts.modified || before.size != facts.size { version += 1 }
        }
        findContents(facts)
        if !facts.isFolder || !facts.exists || facts.isPacked || digest?.folder != facts.path {
            (digest, next) = (nil, nil)
        }
        shown = .file(facts)
    }

    /// A file in an archive has to be taken out before anybody can look into it, and for some files a page has
    /// to be written.
    private func findContents(_ facts: FileFacts) {
        takingOut?.stop()
        takingOut = nil
        let hasPage = facts.exists && LookPage.isPossible(facts.path)
        guard facts.isPacked || hasPage, !facts.isFolder else {
            contents = .at(facts.path)
            return
        }
        guard areContentsShown else {
            contents = .unpacking
            return
        }
        let (goOn, path, most) = (Archives.GoOn(), facts.path, Self.mostUnpacked)
        let isPacked = facts.isPacked
        takingOut = goOn
        Task { [weak self] in
            // Mostly it is quicker than this, and then nothing flickers.
            try? await Task.sleep(for: .milliseconds(150))
            if let self, takingOut === goOn { contents = .unpacking }
        }
        Task { [weak self] in
            let taken = await Paths.inBackground {
                Result { () throws -> (String, LookPage.Look) in
                    let file = isPacked ? try Archives.takeOut(path, atMost: most, goOn) : path
                    return (file, hasPage ? LookPage.look(at: file, named: nameOf(path), goOn) : .file)
                }
            }
            guard let self, takingOut === goOn else { return }
            takingOut = nil
            switch taken {
            case .success((let file, .file)): contents = .at(file)
            case .success((_, .page(let page))): contents = .at(page)
            case .success((_, .model(let model))): contents = .model(model)
            case .failure(let error as Archives.Failure) where error.isLocked: contents = .locked
            case .failure(let error as Archives.Failure) where error.isTooLarge:
                contents = .not("Too large to show it from an archive. Copy it out first.")
            case .failure(let error):
                contents = .not((error as? Archives.Failure)?.message ?? error.localizedDescription)
            }
        }
    }

    func say(_ title: String, _ lines: [String] = [], symbol: String = "") {
        takingOut?.stop()
        takingOut = nil
        request += 1
        path = nil
        (digest, next, brief) = (nil, nil, nil)
        shown = title.isEmpty ? .nothing : .words(title, lines, symbol: symbol)
    }

    /// The lines below the name.
    func facts(of file: FileFacts) -> [FileFacts.Fact] {
        var facts: [FileFacts.Fact] = []
        func add(_ name: String, _ value: String?) {
            if let value, !value.isEmpty { facts.append(.init(name: name, value: value)) }
        }
        func date(_ date: Date?) -> String? { date?.formatted(date: .abbreviated, time: .shortened) }
        add("Link to", file.leadsTo)
        add("Where", shortPath(parentOf(file.path)))
        if file.isFolder, !file.isPacked { add("Inside", inside) }
        if !file.isFolder, file.size >= 1000 { add("Bytes", Texts.count(file.size)) }
        facts += file.more
        add("Created", date(file.created))
        add("Modified", date(file.modified))
        add("Last opened", date(file.opened))
        add("Tags", file.tags.joined(separator: ", "))
        add("From", file.from)
        add("Owner", [file.user, file.group].filter { !$0.isEmpty }.joined(separator: " · "))
        if !file.isPacked {
            add("Access", "\(FileFacts.letters(file.mode))  \(String(file.mode, radix: 8))")
        }
        return facts
    }

    private var inside: String {
        guard let digest, !digest.isLeftOut else { return "not counted, it is on a network" }
        guard let facts = digest.facts else { return digest.isDone ? "not readable" : "…" }
        var text = Texts.files(facts.files)
        if facts.folders > 0 { text += ", " + Texts.folders(facts.folders) }
        return facts.isRunning ? text + "…" : text
    }

    /// "PDF document · 2 MB"
    func summary(of file: FileFacts) -> String {
        // An archive does not always say how large a file will be.
        let size: UInt64? =
            file.isFolder ? digest?.facts?.bytes : file.isPacked && file.size == 0 ? nil : file.size
        return [file.kind, size.map(Texts.size)].compactMap { $0 }.filter { !$0.isEmpty }
            .joined(separator: " · ")
    }
}

/// A file with everything there is to know about it, from top to bottom.
/// Beside the panes, with the ground that a theme has there.
struct InspectorPage: View {
    let model: FileInfoModel

    var body: some View {
        FileInfoPage(model: model).background {
            if let side = Look.now.side { Color(nsColor: side).ignoresSafeArea() }
        }
    }
}

struct FileInfoPage: View {
    let model: FileInfoModel

    var body: some View {
        GeometryReader { room in
            switch model.shown {
            case .nothing:
                Color.clear
            case .words(let title, let lines, let symbol):
                VStack(spacing: 6) {
                    if !symbol.isEmpty {
                        Image(systemName: symbol).font(.system(size: 40)).foregroundStyle(.secondary)
                            .padding(.bottom, 6)
                    }
                    Text(title).font(.headline)
                    ForEach(lines, id: \.self) { Text($0).foregroundStyle(.secondary) }
                }
                .multilineTextAlignment(.center)
                .frame(width: room.size.width, height: room.size.height)
            case .file(let file):
                ScrollView {
                    VStack(alignment: .leading, spacing: 10) {
                        picture(file, height: max(120, room.size.height * 0.42))
                        Text(nameOf(file.path)).font(.headline).textSelection(.enabled)
                        Text(file.exists ? model.summary(of: file) : "It no longer exists")
                            .foregroundStyle(.secondary)
                        if file.exists { lines(file) }
                    }
                    .padding(14)
                    .frame(maxWidth: .infinity, alignment: .leading)
                }
            }
        }
    }

    @ViewBuilder
    private func picture(_ file: FileFacts, height: CGFloat) -> some View {
        if file.exists, file.hasContents, model.areContentsShown {
            ContentsView(model: model, style: .compact).frame(height: height)
        } else if file.exists {
            HStack {
                Spacer()
                Image(nsImage: icon(of: file))
                    .resizable().interpolation(.high).frame(width: 96, height: 96)
                Spacer()
            }
        }
    }

    private func icon(of file: FileFacts) -> NSImage {
        guard file.isPacked else { return NSWorkspace.shared.icon(forFile: file.path) }
        let type = UTType(filenameExtension: (file.path as NSString).pathExtension)
        return NSWorkspace.shared.icon(for: file.isFolder ? .folder : type ?? .data)
    }

    private func lines(_ file: FileFacts) -> some View {
        Grid(alignment: .topLeading, horizontalSpacing: 10, verticalSpacing: 6) {
            ForEach(model.facts(of: file), id: \.name) { fact in
                GridRow {
                    Text(fact.name).foregroundStyle(.secondary).gridColumnAlignment(.trailing)
                    HStack(alignment: .firstTextBaseline, spacing: 6) {
                        Text(fact.value).textSelection(.enabled)
                        if fact.name == "Access" {
                            Button("Change…") { model.onPermissions(file.path) }.controlSize(.small)
                        }
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                }
            }
        }
        .font(.callout)
    }
}

/// The file under the cursor in place of a pane.
struct PreviewPage: View {
    let model: FileInfoModel
    let open: () -> Void
    let edit: () -> Void
    let endEditing: () -> Void
    let close: () -> Void

    private var file: FileFacts? {
        if case .file(let file) = model.shown { file } else { nil }
    }

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 8) {
                if let editor = model.editor {
                    EditorTitle(editor: editor, end: endEditing)
                } else if let file {
                    Text(nameOf(file.path)).fontWeight(.medium).lineLimit(1).truncationMode(.middle)
                    Text(model.summary(of: file)).foregroundStyle(.secondary).lineLimit(1)
                        .layoutPriority(-1)
                }
                Spacer()
                if model.editor == nil, let file {
                    if file.exists, !file.isFolder, !file.isPacked, TextFile.mayBeText(file.path) {
                        Button("Edit Text", systemImage: "pencil", action: edit).help("Edit Text (⇧F3)")
                    }
                    Button("Open", systemImage: "arrow.up.forward.app", action: open)
                        .help("Open")
                }
                Button("Close Preview", systemImage: "xmark", action: close).help("Close Preview")
            }
            .labelStyle(.iconOnly).buttonStyle(.borderless)
            .padding(.horizontal, 12).frame(height: 34)
            Divider()
            if let editor = model.editor {
                EditorView(editor: editor).id(ObjectIdentifier(editor))
            } else if let file, file.exists, file.hasContents {
                ContentsView(model: model, style: .normal)
            } else if let file, file.exists {
                FolderPage(model: model, file: file).id(file.path)
            } else {
                FileInfoPage(model: model)
            }
        }
        .background(Color(nsColor: Look.now.ground))
        .clipShape(RoundedRectangle(cornerRadius: 8))
        .overlay(RoundedRectangle(cornerRadius: 8).strokeBorder(Color(nsColor: Look.now.line)))
        .padding(2)
    }
}

/// The line above a text that is being changed.
struct EditorTitle: View {
    @Bindable var editor: TextEditor
    /// Nothing in a window of its own, which has a button for that.
    var end: (() -> Void)?

    var body: some View {
        if end != nil {
            Text(nameOf(editor.path)).fontWeight(.medium).lineLimit(1).truncationMode(.middle)
            Text(editor.isSaving ? "Saving…" : editor.isChanged ? "Edited" : "").foregroundStyle(.secondary)
                .lineLimit(1).layoutPriority(-1)
            Spacer()
        }
        if editor.isMarkdown {
            Toggle("Source", isOn: $editor.isSource).toggleStyle(.button)
                .help("Shows the text as it is written")
        }
        Button("Save", systemImage: "square.and.arrow.down") { editor.save() }
            .help("Save (⌘S)").disabled(!editor.isUnsaved)
        if let end { Button("Done", systemImage: "checkmark", action: end).help("Back to Reading (Esc)") }
    }
}

/// What is in a file, or why it cannot be shown.
private struct ContentsView: View {
    let model: FileInfoModel
    let style: QLPreviewViewStyle

    var body: some View {
        switch model.contents {
        case .at(let path):
            QuickLookView(path: path, version: model.version, style: style)
        case .model(let thing):
            ModelView(model: thing).padding(8)
        case .unpacking:
            words { ProgressView().controlSize(.small) }
        case .locked:
            words {
                Text("This File Is Protected by a Password")
                Button("Enter Password…") { if let path = model.path { model.onUnlock(path) } }
            }
        case .not(let reason):
            words { Text(reason).foregroundStyle(.secondary) }
        }
    }

    private func words<V: View>(@ViewBuilder _ what: () -> V) -> some View {
        VStack(spacing: 10) { what() }.multilineTextAlignment(.center).padding()
            .frame(maxWidth: .infinity, maxHeight: .infinity)
    }
}

/// What is in a file, as Quick Look shows it.
private struct QuickLookView: NSViewRepresentable {
    let path: String
    let version: Int
    let style: QLPreviewViewStyle

    @MainActor
    final class Coordinator {
        var shown: (path: String, version: Int)?
        var style = QLPreviewViewStyle.normal
    }

    func makeCoordinator() -> Coordinator { Coordinator() }

    /// Views that nobody shows just now. macOS ends the whole program if one is closed that was taken out of
    /// its window before, and one that is never closed keeps its memory. So they are used again instead.
    @MainActor private static var spare: [(style: QLPreviewViewStyle, view: QLPreviewView)] = []

    func makeNSView(context: Context) -> QLPreviewView {
        context.coordinator.style = style
        if let index = Self.spare.firstIndex(where: { $0.style == style }) {
            return Self.spare.remove(at: index).view
        }
        let view = QLPreviewView(frame: .zero, style: style) ?? QLPreviewView()
        view.autostarts = false
        view.shouldCloseWithWindow = false
        return view
    }

    func updateNSView(_ view: QLPreviewView, context: Context) {
        if let shown = context.coordinator.shown, shown.path == path {
            if shown.version != version { view.refreshPreviewItem() }
        } else {
            view.previewItem = URL(fileURLWithPath: path) as NSURL
        }
        context.coordinator.shown = (path, version)
    }

    static func dismantleNSView(_ view: QLPreviewView, coordinator: Coordinator) {
        view.previewItem = nil
        spare.append((coordinator.style, view))
    }
}
