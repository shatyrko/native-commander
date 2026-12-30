import SwiftUI

/// Asks into which format pictures are converted. The names of the new files are visible before anything
/// happens, and so is the size of the first one.
@MainActor
@Observable
final class PicturesModel: SheetModel {
    struct Line: Identifiable {
        let id: Int
        let before: String
        /// Empty if nothing happens with it.
        var after = ""
    }

    static let qualities = [("Small", 60), ("Normal", 80), ("High", 92), ("Best", 100)]
    static let sizes = [0, 3840, 1920, 1280, 640]

    let files: [String]
    /// The folder of the files, and that of the other pane; empty if there is none.
    let here: String
    let there: String
    var format: PictureFiles.Format { didSet { changed() } }
    /// Places in the lists above.
    var quality: Int { didSet { changed() } }
    var size: Int { didSet { changed() } }
    var goesThere: Bool { didSet { look() } }
    var leavesOut: Bool { didSet { plan() } }
    private(set) var lines: [Line] = []
    /// Those that are converted.
    private(set) var chosen: [String] = []
    /// What becomes of the first one.
    private(set) var example = ""
    /// The names in the folder for the new files.
    private var names: Set<String> = []
    @ObservationIgnored private var first: PictureFiles.Picture?
    @ObservationIgnored private var tried: Task<Void, Never>?
    @ObservationIgnored private let store: Store
    @ObservationIgnored var onClose: @MainActor () -> Void = {}
    @ObservationIgnored var onConvert: @MainActor ([String], PictureFiles.Order, String) -> Void = {
        _, _, _ in
    }

    init(_ store: Store, _ files: [String], here: String, there: String) {
        (self.store, self.files) = (store, files)
        self.here = here.isEmpty ? there : here
        self.there = here.isEmpty || here == there ? "" : there
        let settings = store.settings
        let formats = PictureFiles.formats
        format =
            settings.pictureFormat.flatMap { formats.contains($0) ? $0 : nil } ?? formats.first ?? .jpeg
        quality = min(max(settings.pictureQuality, 0), Self.qualities.count - 1)
        size = min(max(settings.pictureSize, 0), Self.sizes.count - 1)
        goesThere = settings.picturesToOther
        leavesOut = settings.pictureLeavesOut
        plan()
        look()
        tryFirst()
    }

    var title: String {
        files.count == 1 ? "Convert Picture" : "Convert \(Texts.count(files.count)) Pictures"
    }
    var folder: String { goesThere && !there.isEmpty ? there : here }
    var order: PictureFiles.Order {
        .init(format: format, quality: Self.qualities[quality].1, longest: Self.sizes[size])
    }

    private func changed() {
        plan()
        tryFirst()
    }

    /// Reads the names in the folder. It may be on a slow server.
    private func look() {
        let folder = folder
        Task { [weak self] in
            let names = await Paths.inBackground {
                (try? FileManager.default.contentsOfDirectory(atPath: folder)) ?? []
            }
            guard let self, self.folder == folder else { return }
            self.names = Set(names.map(Self.same))
            plan()
        }
    }

    /// Most disks of a Mac do not tell large letters from small ones.
    private static func same(_ name: String) -> String {
        name.precomposedStringWithCanonicalMapping.lowercased()
    }

    private func plan() {
        var names = names
        chosen = []
        lines = files.enumerated().map { index, file in
            var line = Line(id: index, before: nameOf(file))
            let stem = nameParts(line.before).base
            var number = 1
            while names.contains(Self.same(NewFile.name(stem, format.ending, number))) { number += 1 }
            if number == 1 || !leavesOut {
                line.after = NewFile.name(stem, format.ending, number)
                names.insert(Self.same(line.after))
                chosen.append(file)
            }
            return line
        }
    }

    /// Makes the first new file, but only in the memory, to show how large it is.
    private func tryFirst() {
        tried?.cancel()
        guard let file = files.first else { return }
        let (order, before) = (order, first)
        tried = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(200))
            guard !Task.isCancelled else { return }
            let found = await Paths.inBackground { Self.test(file, order, before) }
            guard let self else { return }
            // Reading it once is enough.
            if let picture = found.picture { first = picture }
            if !Task.isCancelled { example = Self.text(of: found, file) }
        }
    }

    private struct Tried: Sendable {
        var picture: PictureFiles.Picture?
        /// Bytes, before and after.
        var old: UInt64?
        var new: UInt64 = 0
        var problem = ""
    }

    nonisolated private static func test(
        _ file: String, _ order: PictureFiles.Order, _ before: PictureFiles.Picture?
    ) -> Tried {
        var tried = Tried(picture: before)
        tried.old = (try? FileManager.default.attributesOfItem(atPath: file))?[.size] as? UInt64
        do throws(PictureFiles.Problem) {
            let picture = if let before { before } else { try PictureFiles.read(file, Archives.GoOn()) }
            tried.picture = picture
            tried.new = UInt64(try PictureFiles.write(picture, order).count)
        } catch {
            tried.problem = error.message
        }
        return tried
    }

    private static func text(of tried: Tried, _ file: String) -> String {
        guard tried.problem.isEmpty else { return "“\(nameOf(file))”: \(tried.problem)" }
        let old = tried.old.map { " instead of \(Texts.size($0))" } ?? ""
        return "“\(nameOf(file))” becomes \(Texts.size(tried.new))\(old)."
    }

    func convert() {
        guard !chosen.isEmpty else { return }
        store.settings.pictureFormat = format
        store.settings.pictureQuality = quality
        store.settings.pictureSize = size
        store.settings.pictureLeavesOut = leavesOut
        if !there.isEmpty { store.settings.picturesToOther = goesThere }
        let (files, order, folder) = (chosen, order, folder)
        close()
        onConvert(files, order, folder)
    }

    func close() {
        tried?.cancel()
        onClose()
    }
}

struct PicturesSheet: View {
    @Bindable var model: PicturesModel

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text(model.title).font(.headline)
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 8, verticalSpacing: 10) {
                row("Format") {
                    Picker("Format", selection: $model.format) {
                        ForEach(PictureFiles.formats, id: \.self) { Text($0.title).tag($0) }
                    }
                }
                if model.format.hasQuality {
                    row("Quality") {
                        Picker("Quality", selection: $model.quality) {
                            ForEach(PicturesModel.qualities.indices, id: \.self) {
                                Text(PicturesModel.qualities[$0].0).tag($0)
                            }
                        }
                    }
                }
                row("Longer side") {
                    Picker("Longer side", selection: $model.size) {
                        ForEach(PicturesModel.sizes.indices, id: \.self) {
                            Text($0 == 0 ? "As It Is" : String(PicturesModel.sizes[$0])).tag($0)
                        }
                    }
                }
                if !model.there.isEmpty {
                    row("Save in") {
                        Picker("Save in", selection: $model.goesThere) {
                            Text("This Pane").tag(false)
                            Text("Other Pane").tag(true)
                        }
                    }
                }
                row("Taken names") {
                    Picker("Taken names", selection: $model.leavesOut) {
                        Text("Add a Number").tag(false)
                        Text("Leave It Out").tag(true)
                    }
                }
            }
            .pickerStyle(.segmented)
            ScrollView {
                LazyVStack(spacing: 0) {
                    ForEach(model.lines) { line in
                        HStack(spacing: 8) {
                            name(line.before).foregroundStyle(.secondary)
                            Image(systemName: "arrow.right").foregroundStyle(.tertiary)
                            name(line.after.isEmpty ? "left out, the name is taken" : line.after)
                                .foregroundStyle(line.after.isEmpty ? Color.secondary : Color.primary)
                        }
                        .frame(height: 24)
                    }
                }
            }
            .frame(height: CGFloat(min(max(model.lines.count, 1), 6)) * 24)
            Text(model.example.isEmpty ? " " : model.example).font(.callout).foregroundStyle(.secondary)
                .lineLimit(2)
            HStack {
                Spacer()
                Button("Cancel") { model.close() }.keyboardShortcut(.cancelAction)
                Button("Convert") { model.convert() }.keyboardShortcut(.defaultAction)
                    .disabled(model.chosen.isEmpty)
            }
        }
        .padding(20)
        .frame(width: 580)
    }

    private func row<Content: View>(_ title: String, @ViewBuilder _ content: () -> Content) -> some View {
        GridRow {
            Text(title).foregroundStyle(.secondary)
            content().labelsHidden().fixedSize()
        }
    }

    private func name(_ text: String) -> some View {
        Text(text).lineLimit(1).truncationMode(.middle).frame(maxWidth: .infinity, alignment: .leading)
    }
}

extension MainWindowController {
    func convertPictures(_ files: [String]) {
        guard let places = files.isEmpty ? nil : placesForNew(files) else { return }
        let model = PicturesModel(store, files, here: places.here, there: places.there)
        open(PicturesSheet(model: model), for: model)
        model.onConvert = { [weak self] files, order, folder in
            let steps = files.map { file in
                FileWork.Step(source: file) { goOn, _ in Self.convert(file, order, folder, goOn) }
            }
            // Some formats already use several threads for one picture, and each large one takes a lot of
            // memory.
            let atOnce = min(max(ProcessInfo.processInfo.activeProcessorCount / 4, 1), 4)
            self?.run(FileWork("Converting Pictures", steps, atOnce: atOnce))
        }
    }

    nonisolated private static func convert(
        _ file: String, _ order: PictureFiles.Order, _ folder: String, _ goOn: Archives.GoOn
    ) -> FileWork.Made {
        var made = FileWork.Made(source: file)
        autoreleasepool {
            do throws(PictureFiles.Problem) {
                let picture = try PictureFiles.read(file, goOn)
                guard goOn.goesOn else { return }
                let contents = try PictureFiles.write(picture, order)
                guard goOn.goesOn else { return }
                // The date of a photograph says when it was taken.
                let facts = try? FileManager.default.attributesOfItem(atPath: file)
                let new = NewFile.write(
                    contents, in: folder, stem: nameParts(nameOf(file)).base, ending: order.format.ending,
                    modified: facts?[.modificationDate] as? Date)
                if new.path.isEmpty { made.problem = new.problem } else { made.files = [new.path] }
            } catch {
                made.problem = error.message
            }
        }
        return made
    }
}
