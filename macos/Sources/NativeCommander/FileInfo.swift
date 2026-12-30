import AppKit
import QuickLookUI
import SwiftUI

/// What the inspector, the last column and the preview tell about: one file, several, or none.
@MainActor
@Observable
final class FileInfoModel {
    enum Shown: Equatable {
        case nothing
        case file(FileFacts)
        case words(String, [String], symbol: String)
    }

    private(set) var shown = Shown.nothing
    private(set) var digest: FolderDigest?
    /// Grows when the file was changed, so that its contents are shown again.
    private(set) var version = 0
    /// Whether what is in the file is shown too.
    var areContentsShown = true
    @ObservationIgnored private(set) var path: String?
    @ObservationIgnored private var request = 0

    /// The file before it stays on the screen until this one was read.
    func show(_ path: String) {
        self.path = path
        request += 1
        let now = request
        Task { [weak self] in
            let facts = await FileFacts.read(path)
            guard let self, now == request else { return }
            present(facts)
        }
    }

    private func present(_ facts: FileFacts) {
        if case .file(let before) = shown, before.path == facts.path {
            if before == facts, digest?.isDone != true { return }
            if before.modified != facts.modified || before.size != facts.size { version += 1 }
        }
        if !facts.isFolder || !facts.exists {
            digest = nil
        } else if digest?.folder != facts.path || digest?.isDone == true {
            digest = FolderDigest(facts.path, .notFar)
        }
        shown = .file(facts)
    }

    func say(_ title: String, _ lines: [String] = [], symbol: String = "") {
        request += 1
        path = nil
        digest = nil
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
        if file.isFolder { add("Inside", inside) }
        if !file.isFolder, file.size >= 1000 { add("Bytes", Texts.count(file.size)) }
        facts += file.more
        add("Created", date(file.created))
        add("Modified", date(file.modified))
        add("Last opened", date(file.opened))
        add("Tags", file.tags.joined(separator: ", "))
        add("From", file.from)
        add("Owner", file.owner)
        add("Access", "\(FileFacts.letters(file.mode))  \(String(file.mode, radix: 8))")
        return facts
    }

    private var inside: String {
        guard let digest, !digest.isLeftOut else { return "not counted, it is on a network" }
        guard let facts = digest.facts else { return digest.isDone ? "not readable" : "…" }
        var text = Texts.files(facts.files)
        if facts.folders > 0 {
            text += facts.folders == 1 ? ", 1 folder" : ", \(Texts.count(facts.folders)) folders"
        }
        return facts.isRunning ? text + "…" : text
    }

    /// "PDF document · 2 MB"
    func summary(of file: FileFacts) -> String {
        let size: UInt64? = file.isFolder ? digest?.facts?.bytes : file.size
        return [file.kind, size.map(Texts.size)].compactMap { $0 }.filter { !$0.isEmpty }
            .joined(separator: " · ")
    }
}

/// A file with everything there is to know about it, from top to bottom.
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
        if file.exists, !file.isFolder, model.areContentsShown {
            Contents(path: file.path, version: model.version, style: .compact).frame(height: height)
        } else if file.exists {
            HStack {
                Spacer()
                Image(nsImage: NSWorkspace.shared.icon(forFile: file.path))
                    .resizable().interpolation(.high).frame(width: 96, height: 96)
                Spacer()
            }
        }
    }

    private func lines(_ file: FileFacts) -> some View {
        Grid(alignment: .topLeading, horizontalSpacing: 10, verticalSpacing: 6) {
            ForEach(model.facts(of: file), id: \.name) { fact in
                GridRow {
                    Text(fact.name).foregroundStyle(.secondary).gridColumnAlignment(.trailing)
                    Text(fact.value).textSelection(.enabled)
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
    let close: () -> Void

    private var file: FileFacts? {
        if case .file(let file) = model.shown { file } else { nil }
    }

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 8) {
                if let file {
                    Text(nameOf(file.path)).fontWeight(.medium).lineLimit(1).truncationMode(.middle)
                    Text(model.summary(of: file)).foregroundStyle(.secondary).lineLimit(1)
                        .layoutPriority(-1)
                }
                Spacer()
                if file != nil {
                    Button("Open", systemImage: "arrow.up.forward.app", action: open)
                        .help("Open")
                }
                Button("Close Preview", systemImage: "xmark", action: close).help("Close Preview")
            }
            .labelStyle(.iconOnly).buttonStyle(.borderless)
            .padding(.horizontal, 12).frame(height: 34)
            Divider()
            if let file, file.exists, !file.isFolder {
                Contents(path: file.path, version: model.version, style: .normal)
            } else {
                FileInfoPage(model: model)
            }
        }
        .background(Color(nsColor: .controlBackgroundColor))
        .clipShape(RoundedRectangle(cornerRadius: 8))
        .overlay(RoundedRectangle(cornerRadius: 8).strokeBorder(Color(nsColor: .separatorColor)))
        .padding(2)
    }
}

/// What is in a file, as Quick Look shows it.
private struct Contents: NSViewRepresentable {
    let path: String
    let version: Int
    let style: QLPreviewViewStyle

    @MainActor
    final class Coordinator {
        var shown: (path: String, version: Int)?
    }

    func makeCoordinator() -> Coordinator { Coordinator() }

    func makeNSView(context: Context) -> QLPreviewView {
        let view = QLPreviewView(frame: .zero, style: style) ?? QLPreviewView()
        view.autostarts = false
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

    static func dismantleNSView(_ view: QLPreviewView, coordinator: Coordinator) { view.close() }
}
