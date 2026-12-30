import AppKit
import SwiftUI

/// Where files go in Obsidian.
@MainActor
@Observable
final class ObsidianModel: SheetModel {
    let vaults: [String]
    /// How many files become notes, and how many things are copied as they are.
    let notes: Int
    let others: Int
    var vault: String
    var folder: String
    var isOpened: Bool
    private(set) var problem = ""
    @ObservationIgnored var onClose: @MainActor () -> Void = {}
    @ObservationIgnored var onSend: @MainActor (_ folder: String) -> Void = { _ in }
    @ObservationIgnored private let store: Store

    init(_ store: Store, _ vaults: [String], notes: Int, others: Int) {
        (self.store, self.vaults, self.notes, self.others) = (store, vaults, notes, others)
        let before = store.settings.vault
        vault = vaults.contains(before) ? before : vaults.first ?? ""
        (folder, isOpened) = (store.settings.vaultFolder, store.settings.openInObsidian)
    }

    var about: String {
        var parts: [String] = []
        if notes > 0 {
            parts.append(notes == 1 ? "1 file becomes a note." : "\(Texts.files(notes)) become notes.")
        }
        if others > 0 {
            parts.append(
                others == 1 ? "1 item is copied as it is." : "\(Texts.items(others)) are copied as they are.")
        }
        return parts.joined(separator: " ")
    }

    func send() {
        // Whatever is typed, it stays inside of the vault.
        let parts = folder.split(separator: "/").map { $0.trimmingCharacters(in: .whitespaces) }
        let inside = parts.filter { !$0.isEmpty && $0 != "." && $0 != ".." }.joined(separator: "/")
        let place = inside.isEmpty ? vault : joined(vault, inside)
        do {
            try FileManager.default.createDirectory(atPath: place, withIntermediateDirectories: true)
        } catch {
            problem = error.localizedDescription
            return
        }
        (store.settings.vault, store.settings.vaultFolder) = (vault, inside)
        store.settings.openInObsidian = isOpened
        onClose()
        onSend(place)
    }
}

struct ObsidianSheet: View {
    @Bindable var model: ObsidianModel

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("Send to Obsidian").font(.headline)
            Form {
                Picker("Vault:", selection: $model.vault) {
                    ForEach(model.vaults, id: \.self) { Text(nameOf($0)).tag($0) }
                }
                TextField("Folder:", text: $model.folder, prompt: Text("The top of the vault"))
                if model.notes > 0 { Toggle("Show it in Obsidian", isOn: $model.isOpened) }
            }
            Text(model.problem.isEmpty ? model.about : model.problem).font(.callout)
                .foregroundStyle(model.problem.isEmpty ? Color.secondary : Color.red)
            HStack {
                Spacer()
                Button("Cancel") { model.onClose() }.keyboardShortcut(.cancelAction)
                Button("Send") { model.send() }.keyboardShortcut(.defaultAction)
            }
        }
        .padding(20)
        .frame(width: 460)
    }
}

/// What the window does with documents: reading them as texts, and giving them to Obsidian.
extension MainWindowController {
    private static func isPdf(_ path: String) -> Bool { Documents.reading(of: path) == .printed }

    func addDocumentCommands() {
        let hasChosenPdf = { [weak self] in
            guard let self, isChoiceSmall else { return false }
            return chosenFiles.contains(where: Self.isPdf)
        }
        commands.add(
            "File",
            [
                command("file.toMarkdown", "Convert to Markdown", "text.document") {
                    $0.convertToMarkdown($0.chosenFiles)
                }.possible { [weak self] in
                    guard let self, isChoiceSmall else { return false }
                    let files = chosenFiles
                    return !files.isEmpty && files.allSatisfy { Documents.reading(of: $0) != .unknown }
                },
                command("file.pdfPages", "PDF Pages: Merge, Split, Turn…", "doc.on.doc") {
                    $0.openPdfPages($0.chosenFiles.filter(Self.isPdf))
                }.possible(hasChosenPdf),
                command("file.pdfShrink", "Shrink PDF…", "arrow.down.right.and.arrow.up.left") {
                    $0.openPdfShrink($0.chosenFiles.filter(Self.isPdf))
                }.possible(hasChosenPdf),
                command("file.convertPictures", "Convert Picture…", "photo.badge.arrow.down") {
                    $0.convertPictures($0.chosenFiles.filter(PictureFiles.isPicture))
                }.possible { [weak self] in
                    guard let self, isChoiceSmall else { return false }
                    return chosenFiles.contains(where: PictureFiles.isPicture)
                },
                command("file.toObsidian", "Send to Obsidian…", "paperplane") {
                    $0.sendToObsidian($0.table.chosenPaths)
                }.possible { [weak self] in
                    guard let self else { return false }
                    return !vaults.isEmpty && hasChosenThings && !table.isChoicePacked
                },
            ])
        lookForVaults()
    }

    /// Commands ask this at every step of the cursor, so not about thousands of files.
    private var isChoiceSmall: Bool { table.listing.map { $0.marks.count <= 200 } ?? false }

    private var hasChosenThings: Bool { table.cursorID != nil || (table.listing?.marks.count ?? 0) > 0 }

    /// Whether there is Obsidian at all. Otherwise nobody needs to see a command for it.
    func lookForVaults() {
        let list = Self.listOfVaults
        Task { [weak self] in
            let vaults = await Paths.inBackground { Documents.vaults(in: list) }
            self?.vaults = vaults
        }
    }

    func convertToMarkdown(_ files: [String]) {
        guard let places = files.isEmpty ? nil : placesForNew(files) else { return }
        run(reading(files, into: places.here.isEmpty ? places.there : places.here))
    }

    /// Without a folder the texts are only read.
    private func reading(_ files: [String], into folder: String?) -> FileWork {
        FileWork(
            "Reading the Text",
            files.map { file in
                FileWork.Step(source: file) { goOn, tell in
                    var made = FileWork.Made(source: file)
                    do throws(Documents.Failure) {
                        let document = try Documents.read(file, goOn, tell)
                        if let folder {
                            made.files = try document.save(in: folder, as: nameParts(nameOf(file)).base)
                        } else {
                            made.text = document.markdown
                        }
                    } catch {
                        if !error.isStopped { made.problem = error.text }
                    }
                    return made
                }
            })
    }

    func copyTextOf(_ files: [String]) {
        guard !files.isEmpty else { return }
        run(reading(files, into: nil)) { [weak self] made in
            let text = made.map(\.text).filter { !$0.isEmpty }.joined(separator: "\n")
            if text.allSatisfy(\.isWhitespace) {
                if made.contains(where: \.problem.isEmpty) { self?.bar.say("There is no text in it") }
                return
            }
            Clipboard.put(text: text)
            self?.bar.say("Copied a text of \(Texts.count(text.count)) letters")
        }
    }

    // MARK: Obsidian

    /// Whether a file with this name becomes a note. Pictures stay pictures.
    private func isNote(_ path: String) -> Bool {
        let reading = Documents.reading(of: path)
        return reading == .document || reading == .printed
            || ["txt", "text"].contains((path as NSString).pathExtension.lowercased())
    }

    func sendToObsidian(_ paths: [String]) {
        guard !paths.isEmpty, !vaults.isEmpty else { return }
        let files = Set(chosenFiles)
        let notes = paths.filter { files.contains($0) && isNote($0) }
        let others = paths.filter { !notes.contains($0) }
        let model = ObsidianModel(store, vaults, notes: notes.count, others: others.count)
        open(ObsidianSheet(model: model), for: model)
        model.onSend = { [weak self] folder in
            guard let self else { return }
            if !others.isEmpty {
                startQuietly(
                    CopyModel(
                        operations, .copy, others, to: folder, store.settings, makesDestination: false))
            }
            guard !notes.isEmpty else { return }
            let isOpened = store.settings.openInObsidian
            run(reading(notes, into: folder)) { [weak self] made in self?.tellNotes(made, isOpened) }
        }
    }

    private func tellNotes(_ made: [FileWork.Made], _ isOpened: Bool) {
        let done = made.filter { !$0.files.isEmpty }
        guard let first = done.first?.files.first else { return }
        let files = done.flatMap(\.files)
        let text =
            done.count == 1
            ? "“\(nameOf(first))” is in Obsidian" : "\(Texts.count(done.count)) notes are in Obsidian"
        bar.show(JobBarModel.Notice(text: text, undo: { [weak self] in self?.operations.trash(files) }))
        // Everything that has a meaning in an address has to be written in another way.
        let plain = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._~"
        guard isOpened,
            let path = first.addingPercentEncoding(withAllowedCharacters: CharacterSet(charactersIn: plain)),
            let url = URL(string: "obsidian://open?path=" + path)
        else { return }
        openAddress(url)
    }
}
