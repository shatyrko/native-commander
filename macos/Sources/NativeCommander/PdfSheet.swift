import SwiftUI

/// Pages of one or several PDF files that become one new file or many. Merging, splitting, taking pages out and
/// removing a password are the same thing here.
@MainActor
@Observable
final class PdfModel: SheetModel {
    enum Parts: Hashable {
        case one, each, some
    }

    struct Order: Sendable {
        var files: [[PdfFile.Page]] = []
        var folder = ""
        /// The names of the new files without ".pdf".
        var stems: [String] = []
    }

    let pages: PagesModel
    /// About files that cannot be read.
    let problems: [String]
    let here: String
    /// The folder of the other pane; empty if there is none.
    let there: String
    /// The pages that will be in the new file, in this order.
    private(set) var numbers = ""
    var parts = Parts.one
    var each = 10
    var name: String
    var goesThere: Bool { didSet { look() } }
    /// The names in the folder for the new files.
    private var names: Set<String> = []
    @ObservationIgnored private let store: Store
    @ObservationIgnored private var isTyping = false
    @ObservationIgnored var onClose: @MainActor () -> Void = {}
    @ObservationIgnored var onMake: @MainActor (Order) -> Void = { _ in }

    init(_ store: Store, _ files: [PdfFile], _ problems: [String], here: String, there: String) {
        (self.store, self.problems) = (store, problems)
        self.here = here.isEmpty ? there : here
        self.there = here.isEmpty || here == there ? "" : there
        pages = PagesModel(files)
        name = files.count == 1 ? nameParts(nameOf(files[0].path)).base : "Merged"
        goesThere = store.settings.pdfToOther
        numbers = PdfFile.text(of: pages.numbersIn)
        pages.onChange = { [weak self] in
            // While somebody writes there, the text stays as it is.
            guard let self, !isTyping else { return }
            numbers = PdfFile.text(of: pages.numbersIn)
        }
        look()
    }

    var title: String {
        let files = pages.files
        return files.count == 1
            ? "Pages of “\(nameOf(files[0].path))”" : "Pages of \(Texts.count(files.count)) PDF Files"
    }
    var folder: String { goesThere && !there.isEmpty ? there : here }

    // MARK: The pages as a text

    private var typedPages: [Int]? { PdfFile.pages(in: numbers, of: pages.pages.count) }

    func write(_ text: String) {
        guard text != numbers else { return }
        numbers = text
        isTyping = true
        if let typedPages { pages.setNumbersIn(typedPages) }
        isTyping = false
    }

    /// Writes it in the usual way as soon as somebody is done with it.
    func finishTyping() { if typedPages != nil { numbers = PdfFile.text(of: pages.numbersIn) } }

    // MARK: The new files

    /// Reads the names in the folder. It may be on a slow server.
    private func look() {
        let folder = folder
        Task { [weak self] in
            let names = await Paths.inBackground {
                (try? FileManager.default.contentsOfDirectory(atPath: folder)) ?? []
            }
            guard let self, self.folder == folder else { return }
            self.names = Set(names.map { $0.precomposedStringWithCanonicalMapping.lowercased() })
        }
    }

    private var plainName: String { name.trimmingCharacters(in: .whitespaces) }

    var order: Order {
        var order = Order(folder: folder)
        let wanted = pages.pages.filter(\.isIn).map {
            PdfFile.Page(file: $0.file, page: $0.page, turns: $0.turns)
        }
        let size = parts == .one ? max(1, wanted.count) : parts == .each ? 1 : each
        guard size > 0 else { return order }
        for start in stride(from: 0, to: wanted.count, by: size) {
            order.files.append(Array(wanted[start..<min(start + size, wanted.count)]))
        }
        // All numbers have the same length, so the files stand in their order everywhere.
        let digits = String(order.files.count).count
        order.stems = order.files.indices.map { index in
            let number = String(index + 1)
            let zeros = String(repeating: "0", count: digits - number.count)
            return parts == .one ? plainName : "\(plainName) \(zeros)\(number)"
        }
        return order
    }

    private func newName(_ stem: String) -> String {
        for number in 1..<10_000 {
            let name = NewFile.name(stem, ".pdf", number)
            if !names.contains(name.precomposedStringWithCanonicalMapping.lowercased()) { return name }
        }
        return stem + ".pdf"
    }

    private var isName: Bool { !plainName.isEmpty && !plainName.contains("/") }
    var isPossible: Bool { typedPages != nil && isName && !order.files.isEmpty }
    var isFine: Bool { typedPages != nil && !pages.numbersIn.isEmpty }

    var summary: String {
        let (all, count) = (pages.pages, pages.numbersIn.count)
        var parts: [String] = []
        if typedPages == nil {
            parts.append("There are only the pages 1 to \(all.count).")
        } else if count == 0 {
            parts.append("All pages are left out.")
        } else if count == all.count {
            parts.append(count == 1 ? "One page." : "All \(Texts.count(count)) pages.")
        } else {
            parts.append("\(Texts.count(count)) of \(Texts.count(all.count)) pages.")
        }
        let turned = all.filter { $0.isIn && $0.turns != 0 }.count
        if typedPages != nil, turned > 0 { parts.append("\(Texts.count(turned)) turned.") }
        let order = order
        if isName, let first = order.stems.first, let last = order.stems.last {
            parts.append(
                order.files.count == 1
                    ? "The new file is “\(newName(first))”."
                    : "\(Texts.count(order.files.count)) new files, from “\(newName(first))” to "
                        + "“\(newName(last))”.")
        }
        if pages.files.contains(where: \.isLocked) { parts.append("It will have no password.") }
        return parts.joined(separator: " ")
    }

    var button: String {
        let count = order.files.count
        return count > 1 ? "Make \(Texts.count(count)) PDF Files" : "Make PDF"
    }

    func make() {
        guard isPossible else { return }
        if !there.isEmpty { store.settings.pdfToOther = goesThere }
        let order = order
        onClose()
        onMake(order)
    }
}

struct PdfSheet: View {
    @Bindable var model: PdfModel
    /// The pictures get what the window leaves over.
    let height: CGFloat
    @FocusState private var isTyping: Bool

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(model.title).font(.headline).lineLimit(1).truncationMode(.middle)
            HStack {
                TextField(
                    "Pages", text: Binding(get: { model.numbers }, set: { model.write($0) }),
                    prompt: Text("Such as 1-3, 7")
                )
                .focused($isTyping)
                .help("The pages that will be in the new file, in this order")
                tool("Turn to the Left (⇧R)", "rotate.left") { model.pages.turn(-1) }
                tool("Turn to the Right (R)", "rotate.right") { model.pages.turn(1) }
                tool("Leave Out or Take Again (⌫)", "trash") { model.pages.switchIn() }
                tool("Undo (⌘Z)", "arrow.uturn.backward") { model.pages.undo() }
                    .disabled(!model.pages.canUndo)
                Divider().frame(height: 16)
                tool("Smaller Pages (⌘-)", "minus.magnifyingglass") { model.pages.zoom(-1) }
                tool("Larger Pages (⌘+)", "plus.magnifyingglass") { model.pages.zoom(1) }
            }
            PagesView(model.pages)
                .frame(height: height)
                .background(.quaternary.opacity(0.4), in: RoundedRectangle(cornerRadius: 8))
            Text(model.summary).font(.callout)
                .foregroundStyle(model.isFine ? Color.secondary : Color.orange)
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 8, verticalSpacing: 10) {
                GridRow {
                    Text("Make").foregroundStyle(.secondary)
                    HStack {
                        Picker("Make", selection: $model.parts) {
                            Text("One File").tag(PdfModel.Parts.one)
                            Text("One per Page").tag(PdfModel.Parts.each)
                            Text("Every").tag(PdfModel.Parts.some)
                        }
                        .labelsHidden().pickerStyle(.segmented).fixedSize()
                        if model.parts == .some {
                            TextField("Pages in each file", value: $model.each, format: .number)
                                .labelsHidden().frame(width: 60)
                            Text("pages").foregroundStyle(.secondary)
                        }
                    }
                }
                GridRow {
                    Text("Name").foregroundStyle(.secondary)
                    HStack {
                        TextField("Name", text: $model.name)
                        Text(".pdf").foregroundStyle(.secondary)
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
                Button("Cancel") { model.onClose() }.keyboardShortcut(.cancelAction)
                Button(model.button) { model.make() }.keyboardShortcut(.defaultAction)
                    .disabled(!model.isPossible)
            }
        }
        .padding(20)
        .frame(width: 760)
        .onChange(of: isTyping) { if !isTyping { model.finishTyping() } }
    }

    private func tool(_ title: String, _ symbol: String, _ run: @escaping () -> Void) -> some View {
        Button(title, systemImage: symbol, action: run)
            .labelStyle(.iconOnly).buttonStyle(.borderless).help(title)
    }
}

/// Where new files go.
struct PanePicker: View {
    @Binding var isOther: Bool

    var body: some View {
        Picker("Save in", selection: $isOther) {
            Text("This Pane").tag(false)
            Text("Other Pane").tag(true)
        }
        .labelsHidden().pickerStyle(.segmented).fixedSize()
    }
}

/// Says that files are being read, as long as that takes.
@MainActor
final class WaitModel: SheetModel {
    let title: String
    let text: String
    let goOn = Archives.GoOn()
    var onClose: @MainActor () -> Void = {}

    init(_ title: String, _ text: String) { (self.title, self.text) = (title, text) }
}

struct WaitSheet: View {
    let model: WaitModel

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(model.title).font(.headline)
            Text(model.text).lineLimit(1).truncationMode(.middle).foregroundStyle(.secondary)
            ProgressView().progressViewStyle(.linear)
            HStack {
                Spacer()
                Button("Cancel") {
                    model.goOn.stop()
                    model.onClose()
                }
                .keyboardShortcut(.cancelAction)
            }
        }
        .padding(20)
        .frame(width: 400)
    }
}

extension MainWindowController {
    private static let slowOpening = 500

    /// Opens PDF files in the background and asks for the passwords that are needed. All contents stay in the
    /// memory, or only those of the first one. Nothing if the person gives up.
    private func openPdfFiles(_ paths: [String], keepsAll: Bool) async
        -> (files: [PdfFile], problems: [String])?
    {
        var (files, problems): ([PdfFile], [String]) = ([], [])
        for path in paths {
            let waiting = WaitModel("Reading the Pages", nameOf(path))
            let slow = Task { [weak self] in
                try? await Task.sleep(for: .milliseconds(Self.slowOpening))
                guard !Task.isCancelled, let self, window?.attachedSheet == nil else { return }
                open(WaitSheet(model: waiting), for: waiting)
            }
            let opened = await Paths.inBackground { Self.openPdf(path, "") }
            slow.cancel()
            guard waiting.goOn.goesOn, isStarted else { return nil }
            waiting.onClose()
            switch opened {
            case .success(let file):
                files.append(keepsAll || files.isEmpty ? file : file.light)
            case .failure(let problem) where problem.needsPassword:
                switch await askForPassword(ofPdf: path, isAlone: paths.count == 1) {
                case .cancelled: return nil
                case .skipped: continue
                case .unlocked(let file): files.append(keepsAll || files.isEmpty ? file : file.light)
                }
            case .failure(let problem):
                problems.append("\(nameOf(path)): \(problem.message)")
            }
        }
        if files.isEmpty {
            if !problems.isEmpty {
                showProblem("These Pages Cannot Be Read", problems.joined(separator: "\n"))
            }
            return nil
        }
        return (files, problems)
    }

    nonisolated private static func openPdf(_ path: String, _ password: String)
        -> Result<PdfFile, PdfFile.Problem>
    {
        do throws(PdfFile.Problem) {
            return .success(try PdfFile(path, password: password))
        } catch {
            return .failure(error)
        }
    }

    @MainActor
    private final class PdfBox {
        var file: PdfFile?
    }

    private enum PdfAnswer {
        case unlocked(PdfFile), skipped, cancelled
    }

    private func askForPassword(ofPdf path: String, isAlone: Bool) async -> PdfAnswer {
        await withCheckedContinuation { continuation in
            let found = PdfBox()
            let model = PasswordModel(archive: path, canSkip: !isAlone, skipTitle: "Leave It Out") {
                password in
                switch await Paths.inBackground({ Self.openPdf(path, password) }) {
                case .success(let file):
                    found.file = file
                    return nil
                case .failure(let problem): return problem.message
                }
            }
            passwordSheet = model
            let sheet = present(PasswordSheet(model: model))
            model.onEnd = { [weak self, weak sheet] end in
                self?.passwordSheet = nil
                sheet?.end()
                if self?.window?.attachedSheet == nil { self?.active.takeKeys() }
                let answer: PdfAnswer =
                    switch end {
                    case .unlocked: found.file.map(PdfAnswer.unlocked) ?? .cancelled
                    case .skipped: .skipped
                    case .cancelled: .cancelled
                    }
                // The next window can only come when this one has gone.
                DispatchQueue.main.async { continuation.resume(returning: answer) }
            }
        }
    }

    func openPdfPages(_ paths: [String]) {
        guard let places = paths.isEmpty ? nil : placesForNew(paths) else { return }
        Task { [weak self] in
            guard let self, let (files, problems) = await openPdfFiles(paths, keepsAll: true) else { return }
            let model = PdfModel(store, files, problems, here: places.here, there: places.there)
            let room = (window?.frame.height ?? 800) - 360
            open(PdfSheet(model: model, height: min(max(room, 200), 560)), for: model)
            model.onMake = { [weak self] order in
                let steps = zip(order.stems, order.files).map { stem, pages in
                    Self.pdfStep(joined(order.folder, stem + ".pdf"), order.folder, stem) {
                        (goOn: Archives.GoOn) throws(PdfFile.Problem) -> Data in
                        try PdfFile.make(files, pages, goOn)
                    }
                }
                self?.run(FileWork("Making PDF Files", steps, atOnce: 2))
            }
        }
    }

    func openPdfShrink(_ paths: [String]) {
        guard let places = paths.isEmpty ? nil : placesForNew(paths) else { return }
        Task { [weak self] in
            guard let self, let (files, problems) = await openPdfFiles(paths, keepsAll: false) else { return }
            let model = ShrinkModel(store, files, problems, here: places.here, there: places.there)
            open(ShrinkSheet(model: model), for: model)
            model.start(scale: window?.backingScaleFactor ?? 2)
            model.onShrink = { [weak self] order in
                let steps = zip(files, order.stems).enumerated().map { index, one in
                    let (file, ready) = (one.0, index == 0 ? order.ready : Data())
                    return Self.pdfStep(file.path, order.folder, one.1) {
                        (goOn: Archives.GoOn) throws(PdfFile.Problem) -> Data in
                        ready.isEmpty ? try file.smaller(order.fineness, goOn) : ready
                    }
                }
                // Each of them uses several threads.
                self?.run(FileWork("Shrinking PDF Files", steps))
            }
        }
    }

    /// Writes what `make` gives into a new file.
    nonisolated private static func pdfStep(
        _ source: String, _ folder: String, _ stem: String,
        _ make: @escaping @Sendable (Archives.GoOn) throws(PdfFile.Problem) -> Data
    ) -> FileWork.Step {
        FileWork.Step(source: source) { goOn, _ in
            var made = FileWork.Made(source: source)
            do throws(PdfFile.Problem) {
                let contents = try make(goOn)
                guard goOn.goesOn, !contents.isEmpty else { return made }
                let new = NewFile.write(contents, in: folder, stem: stem, ending: ".pdf")
                if new.path.isEmpty { made.problem = new.problem } else { made.files = [new.path] }
            } catch {
                made.problem = error.message
            }
            return made
        }
    }
}
