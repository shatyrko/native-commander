import SwiftUI

extension PdfFile {
    /// The contents of a smaller file. A problem if it would not be smaller. Takes long.
    func smaller(_ fineness: Fineness, _ goOn: Archives.GoOn) throws(Problem) -> Data {
        let file = try whole()
        let contents = try file.shrunk(fineness, goOn).contents
        if contents.count >= file.size { throw Problem("It cannot get smaller this way.") }
        return contents
    }
}

/// Asks how small PDF files should be. Every answer is tried with the first file, so its real size and its real
/// looks are visible before anything happens.
@MainActor
@Observable
final class ShrinkModel: SheetModel {
    struct Order: Sendable {
        let fineness: PdfFile.Fineness
        let folder: String
        /// The names of the new files without ".pdf".
        let stems: [String]
        /// The new first file, if it is made already.
        let ready: Data
    }

    struct Tried: Sendable {
        var size = 0
        var pictures = 0
        /// Empty if it is too long to be kept.
        var contents = Data()
        var pieces: PdfFile.Pieces?
        var problem = ""
    }

    static let finenesses = [
        PdfFile.Fineness(dots: 100, quality: 55), PdfFile.Fineness(dots: 150, quality: 72),
        PdfFile.Fineness(dots: 250, quality: 88),
    ]
    static let titles = ["Small", "Medium", "Large"]
    /// Of each of the two pictures, in points.
    nonisolated static let piece = CGSize(width: 294, height: 190)
    /// A little larger than on paper, so that a difference can be seen.
    nonisolated private static let perInch: CGFloat = 144
    /// Bytes. Longer files are made again instead of being kept.
    nonisolated private static let mostKept = 100_000_000

    let files: [PdfFile]
    let problems: [String]
    let here: String
    let there: String
    var level: Int
    var name: String
    var goesThere: Bool
    private(set) var tried: [Int: Tried] = [:]
    @ObservationIgnored private let goOn = Archives.GoOn()
    @ObservationIgnored private let store: Store
    @ObservationIgnored var onClose: @MainActor () -> Void = {}
    @ObservationIgnored var onShrink: @MainActor (Order) -> Void = { _ in }

    init(_ store: Store, _ files: [PdfFile], _ problems: [String], here: String, there: String) {
        (self.store, self.files, self.problems) = (store, files, problems)
        self.here = here.isEmpty ? there : here
        self.there = here.isEmpty || here == there ? "" : there
        level = min(max(store.settings.pdfFineness, 0), Self.finenesses.count - 1)
        goesThere = store.settings.pdfToOther
        name = Self.stem(of: files[0])
    }

    deinit { goOn.stop() }

    private static func stem(of file: PdfFile) -> String { nameParts(nameOf(file.path)).base + " small" }

    /// Makes the first file as small as wanted, and then in the other ways, to show what comes out.
    func start(scale: CGFloat) {
        let (file, goOn) = (files[0], goOn)
        Task { [weak self] in
            while goOn.goesOn {
                guard let level = self?.next() else { return }
                let fineness = Self.finenesses[level]
                let tried = await Paths.inBackground { Self.test(file, fineness, scale, goOn) }
                self?.tried[level] = tried
            }
        }
    }

    private func next() -> Int? {
        tried[level] == nil ? level : Self.finenesses.indices.first { tried[$0] == nil }
    }

    nonisolated private static func test(
        _ file: PdfFile, _ fineness: PdfFile.Fineness, _ scale: CGFloat, _ goOn: Archives.GoOn
    ) -> Tried {
        var tried = Tried()
        do throws(PdfFile.Problem) {
            let made = try file.shrunk(fineness, goOn)
            (tried.size, tried.pictures) = (made.contents.count, made.pictures)
            if made.pictures > 0, goOn.goesOn {
                tried.pieces = file.beforeAndAfter(
                    made, width: Int(piece.width * scale), height: Int(piece.height * scale),
                    perInch: perInch * scale)
            }
            if tried.size <= mostKept { tried.contents = made.contents }
        } catch {
            tried.problem = error.message
        }
        return tried
    }

    // MARK: What it means

    private func isSmaller(_ one: Tried) -> Bool { one.size > 0 && one.size < files[0].size }
    private func size(_ bytes: Int) -> String { Texts.size(UInt64(max(0, bytes))) }

    var title: String {
        files.count == 1 ? "Shrink “\(nameOf(files[0].path))”" : "Shrink \(Texts.count(files.count)) PDF Files"
    }
    func title(of level: Int) -> String {
        guard let one = tried[level] else { return Self.titles[level] }
        return "\(Self.titles[level])  \(size(isSmaller(one) ? one.size : files[0].size))"
    }
    var about: String {
        let uses = ["Enough for a look on the screen", "Good for reading and sending", "Good for printing"]
        let dots = Self.finenesses[level].dots
        return "\(uses[level]): \(dots) dots per inch. Letters and lines stay as sharp as they are."
    }

    var summary: String {
        let (now, isAlone) = (files[0].size, files.count == 1)
        var parts: [String] = []
        if let one = tried[level] {
            if !one.problem.isEmpty {
                parts.append(one.problem)
            } else if isSmaller(one) {
                let less = max(1, Int((100 - 100 * Double(one.size) / Double(now)).rounded()))
                parts.append(
                    isAlone
                        ? "\(size(now)) become \(size(one.size)), that is \(less) % less."
                        : "“\(nameOf(files[0].path))” becomes \(size(one.size)) instead of \(size(now)).")
                if one.pictures > 0 {
                    parts.append(
                        one.pictures == 1
                            ? "One picture loses some detail."
                            : "\(Texts.count(one.pictures)) pictures lose some detail.")
                }
            } else {
                parts.append(
                    (isAlone ? "It" : "“\(nameOf(files[0].path))”") + " cannot get smaller this way.")
            }
        } else {
            parts.append("Now it has \(size(now)).")
        }
        if files.contains(where: \.isLocked) { parts.append("The new file has no password.") }
        return parts.joined(separator: " ")
    }

    private var plainName: String { name.trimmingCharacters(in: .whitespaces) }

    var isPossible: Bool {
        let isWorth = files.count > 1 || tried[level].map(isSmaller) ?? true
        return isWorth && !plainName.isEmpty && !plainName.contains("/")
    }

    func shrink() {
        guard isPossible else { return }
        store.settings.pdfFineness = level
        if !there.isEmpty { store.settings.pdfToOther = goesThere }
        let one = tried[level]
        let order = Order(
            fineness: Self.finenesses[level], folder: goesThere && !there.isEmpty ? there : here,
            stems: files.count == 1 ? [plainName] : files.map(Self.stem),
            ready: one.map(isSmaller) == true ? one?.contents ?? Data() : Data())
        close()
        onShrink(order)
    }

    func close() {
        goOn.stop()
        onClose()
    }
}

struct ShrinkSheet: View {
    @Bindable var model: ShrinkModel

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text(model.title).font(.headline).lineLimit(1).truncationMode(.middle)
            Picker("Size", selection: $model.level) {
                ForEach(ShrinkModel.titles.indices, id: \.self) { Text(model.title(of: $0)).tag($0) }
            }
            .pickerStyle(.segmented).labelsHidden()
            Text(model.about).font(.callout).foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
            pieces
            Text(model.summary).fixedSize(horizontal: false, vertical: true)
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 8, verticalSpacing: 10) {
                if model.files.count == 1 {
                    GridRow {
                        Text("Name").foregroundStyle(.secondary)
                        HStack {
                            TextField("Name", text: $model.name)
                            Text(".pdf").foregroundStyle(.secondary)
                        }
                    }
                }
                if !model.there.isEmpty {
                    GridRow {
                        Text("Save in").foregroundStyle(.secondary)
                        PanePicker(isOther: $model.goesThere)
                    }
                }
            }
            if !model.problems.isEmpty {
                Label(model.problems.joined(separator: "\n"), systemImage: "exclamationmark.triangle")
                    .font(.callout).foregroundStyle(.orange)
            }
            HStack {
                Spacer()
                Button("Cancel") { model.close() }.keyboardShortcut(.cancelAction)
                Button("Shrink") { model.shrink() }.keyboardShortcut(.defaultAction)
                    .disabled(!model.isPossible)
            }
        }
        .padding(20)
        .frame(width: ShrinkModel.piece.width * 2 + 52)
    }

    /// The same piece of a page twice: as it is, and as it will be.
    @ViewBuilder private var pieces: some View {
        let tried = model.tried[model.level]
        if let pieces = tried?.pieces {
            HStack(spacing: 12) {
                piece(pieces.before, "Now")
                piece(pieces.after, "Then")
            }
        } else {
            Text(
                tried == nil
                    ? "Trying it…" : tried?.pictures == 0 ? "No picture changes." : "There is no preview."
            )
            .foregroundStyle(.secondary)
            .frame(maxWidth: .infinity)
            .frame(height: ShrinkModel.piece.height + 22)
            .background(.quaternary.opacity(0.4), in: RoundedRectangle(cornerRadius: 8))
        }
    }

    private func piece(_ image: CGImage, _ title: String) -> some View {
        VStack(spacing: 6) {
            Image(decorative: image, scale: 1).resizable()
                .frame(width: ShrinkModel.piece.width, height: ShrinkModel.piece.height)
                .clipShape(RoundedRectangle(cornerRadius: 8))
            Text(title).font(.caption).foregroundStyle(.secondary)
        }
    }
}
