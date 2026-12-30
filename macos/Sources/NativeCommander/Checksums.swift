import AppKit
import CNativeCommander
import SwiftUI
import os

/// Is asked by the core again and again while it counts.
private func countingGoesOn(_ context: UnsafeMutableRawPointer?, _ done: UInt64) -> Bool {
    guard let context else { return true }
    return Unmanaged<Checksums.Progress>.fromOpaque(context).takeUnretainedValue().tell(done)
}

/// Checksums of files.
enum Checksums {
    enum Way: UInt8, CaseIterable, Sendable {
        case md5, sha1, sha256, sha512

        var title: String {
            switch self {
            case .md5: "MD5"
            case .sha1: "SHA-1"
            case .sha256: "SHA-256"
            case .sha512: "SHA-512"
            }
        }
        var bit: UInt32 { 1 << UInt32(rawValue) }
        /// The usual one comes first.
        static let inOrder: [Way] = [.sha256, .sha512, .sha1, .md5]
    }

    struct Sum: Equatable, Hashable, Sendable {
        let way: Way
        let bytes: [UInt8]

        /// Nothing if the core has found none.
        fileprivate init?(_ raw: NcChecksum) {
            guard raw.length > 0, let way = Way(rawValue: raw.way) else { return nil }
            self.way = way
            bytes = withUnsafeBytes(of: raw.bytes) { Array($0.prefix(Int(raw.length))) }
        }

        fileprivate var raw: NcChecksum {
            var raw = NcChecksum()
            raw.way = way.rawValue
            raw.length = UInt8(bytes.count)
            withUnsafeMutableBytes(of: &raw.bytes) { $0.copyBytes(from: bytes) }
            return raw
        }

        var digits: String { bytes.map { String(format: "%02x", $0) }.joined() }
        /// "2cf24dba…938b9824"
        var short: String { "\(digits.prefix(8))…\(digits.suffix(8))" }
    }

    /// The one in a text that somebody has copied from a page.
    static func find(in text: String) -> Sum? {
        let bytes = Array(text.utf8)
        var raw = NcChecksum()
        return nc_checksum_find(bytes, bytes.count, &raw) ? Sum(raw) : nil
    }

    struct Claim: Sendable {
        /// Seen from the folder of the list.
        var path: String
        let sum: Sum
    }

    /// Bytes. Longer lists are no lists.
    private static let longestList: UInt64 = 64 << 20
    /// Bytes of a file in an archive.
    private static let mostUnpacked: UInt64 = 4 << 30

    /// Whether this file is a list of checksums, by its name.
    static func isList(_ path: String) -> Bool {
        let name = Array(nameOf(path).utf8)
        return nc_claims_is_name(name, name.count)
    }

    /// Nothing if it is none after all. Takes a while.
    static func readList(_ path: String, atMost longest: UInt64 = longestList) -> [Claim] {
        var place = path
        if Archives.isInside(path) {
            guard let copy = try? Archives.takeOut(path, atMost: longest) else { return [] }
            place = copy
        }
        guard size(of: place) <= longest, let text = try? Data(contentsOf: URL(fileURLWithPath: place)) else {
            return []
        }
        let found = text.withUnsafeBytes {
            nc_claims_read($0.bindMemory(to: UInt8.self).baseAddress, $0.count)
        }
        guard let found else { return [] }
        defer { nc_claims_free(found) }
        return UnsafeBufferPointer(start: found.pointee.claims, count: found.pointee.count).compactMap { one in
            guard let sum = Sum(one.sum) else { return nil }
            let bytes = UnsafeBufferPointer(start: one.path.bytes, count: one.path.length)
            var name = String(decoding: bytes, as: UTF8.self)
            while name.hasPrefix("./") { name.removeFirst(2) }
            // One without a name belongs to the file that is called like the list: "film.mkv.md5".
            return Claim(path: name.isEmpty ? nameParts(nameOf(path)).base : name, sum: sum)
        }
    }

    /// The text of a list, as sha256sum writes it.
    static func list(of claims: [Claim]) -> String {
        let text = Archives.withTexts(claims.map(\.path)) { names in
            let raw = zip(names, claims).map { NcClaim(path: $0, sum: $1.sum.raw) }
            return nc_claims_write(raw, raw.count)
        }
        defer { nc_bytes_free(text) }
        return String(decoding: UnsafeBufferPointer(start: text.data, count: text.length), as: UTF8.self)
    }

    fileprivate static func size(of path: String) -> UInt64 {
        var facts = stat()
        return stat(path, &facts) == 0 ? UInt64(max(0, facts.st_size)) : 0
    }

    /// How far the counting has come, and what it knows already.
    final class Progress: Sendable {
        fileprivate struct State {
            var before: UInt64 = 0
            var done: UInt64 = 0
            var total: UInt64 = 0
            var beside: [Beside] = []
            var counted: [(index: Int, counted: Counted)] = []
        }
        fileprivate let state = OSAllocatedUnfairLock(initialState: State())
        let goOn = Archives.GoOn()

        fileprivate func tell(_ done: UInt64) -> Bool {
            state.withLock { $0.done = $0.before + done }
            return goOn.goesOn
        }
    }

    struct Counted: Sendable {
        var sums: [Way: Sum] = [:]
        var problem = ""
        var isMissing = false
    }

    /// A list beside a file that says something about it.
    struct Beside: Sendable {
        let list: String
        let sum: Sum
    }

    /// Counts a file, also one in an archive. Takes long.
    static func count(_ path: String, _ ways: [Way], _ progress: Progress) -> Counted {
        var counted = Counted()
        var place = path
        if Archives.isInside(path) {
            do {
                place = try Archives.takeOutForMyself(path, atMost: mostUnpacked, progress.goOn)
            } catch let failure as Archives.Failure {
                counted.isMissing = failure.code == NC_ERROR_NOT_FOUND.rawValue
                counted.problem = failure.message
                return counted
            } catch {
                counted.problem = error.localizedDescription
                return counted
            }
        }
        defer { if place != path { unlink(place) } }
        progress.state.withLock { $0.before = $0.done }
        let (bytes, wanted) = (Array(place.utf8), ways.reduce(0) { $0 | $1.bit })
        var (sums, error) = (Array(repeating: NcChecksum(), count: Way.allCases.count), NcError())
        _ = withExtendedLifetime(progress) {
            nc_checksums(
                bytes, bytes.count, wanted, &sums, countingGoesOn,
                Unmanaged.passUnretained(progress).toOpaque(), &error)
        }
        counted.isMissing = error.code == NC_ERROR_NOT_FOUND.rawValue
        if error.code != NC_OK.rawValue, error.code != NC_ERROR_STOPPED.rawValue {
            counted.problem = error.text
        }
        for sum in sums.compactMap(Sum.init) { counted.sums[sum.way] = sum }
        return counted
    }

    /// Lists beside a file are read without being asked for, so they have to be short, and few.
    fileprivate static func beside(_ file: String) -> [Beside] {
        let folder = parentOf(file)
        let names = (try? FileManager.default.contentsOfDirectory(atPath: folder)) ?? []
        let lists = names.map { joined(folder, $0) }.filter { isList($0) && $0 != file }
        return lists.sorted().prefix(30).flatMap { list in
            readList(list, atMost: 4 << 20).filter { $0.path == nameOf(file) }
                .map { Beside(list: nameOf(list), sum: $0.sum) }
        }
    }
}

/// Counts the checksums of files as soon as it opens. For one file it shows all of them and compares them
/// with one from somewhere else, for several it says which ones are the same, and a list of checksums is
/// compared with the files that it names.
@MainActor
@Observable
final class ChecksumsModel: SheetModel {
    enum Purpose {
        case one, several, check
    }
    enum State {
        case waiting, plain, good, bad
    }
    struct Line: Identifiable {
        let id: Int
        var state = State.waiting
        let name: String
        var text = "…"
    }
    struct Verdict {
        var text = ""
        var state = State.plain
        var isWarning = false
    }

    let files: [String]
    /// The names in a new list are seen from here.
    let folder: String
    /// What a list says about the files, one for each of them; then they are checked.
    let claims: [Checksums.Claim]
    let purpose: Purpose
    /// What somebody has pasted to compare it.
    var typed = ""
    private(set) var counted: [Checksums.Counted?]
    private(set) var lines: [Line] = []
    private(set) var isDone = false
    private var summary = Verdict()
    private var beside: [Checksums.Beside] = []
    private var amount: (done: UInt64, total: UInt64) = (0, 0)
    @ObservationIgnored private let progress = Checksums.Progress()
    @ObservationIgnored var onClose: @MainActor () -> Void = {}
    /// Somebody wants a file with this text and this name.
    @ObservationIgnored var onSave: @MainActor (_ text: String, _ stem: String, _ ending: String) -> Void = {
        _, _, _ in
    }

    init(_ files: [String], from folder: String, claims: [Checksums.Claim] = []) {
        (self.files, self.folder, self.claims) = (files, folder, claims)
        purpose = !claims.isEmpty ? .check : files.count > 1 ? .several : .one
        counted = Array(repeating: nil, count: files.count)
        // Most people have copied it already.
        if purpose == .one, let text = Clipboard.textWithoutAsking,
            let sum = Checksums.find(in: String(text.prefix(2000)))
        {
            typed = sum.digits
        }
        updateLines()
    }

    deinit { progress.goOn.stop() }

    var title: String {
        switch purpose {
        case .one: "Checksums of “\(nameOf(files[0]))”"
        case .several: "Compare \(Texts.files(files.count))"
        case .check: "Check \(Texts.files(files.count))"
        }
    }

    // MARK: Counting

    func start() {
        let (files, claims, purpose, progress) = (files, claims, purpose, progress)
        DispatchQueue.global(qos: .userInitiated).async {
            let total = files.reduce(0) { $0 + Checksums.size(of: $1) }
            let beside = purpose == .one ? Checksums.beside(files[0]) : []
            progress.state.withLock { ($0.total, $0.beside) = (total, beside) }
            for (index, file) in files.enumerated() where progress.goOn.goesOn {
                let ways: [Checksums.Way] =
                    switch purpose {
                    case .one: Checksums.Way.allCases
                    case .several: [.sha256]
                    case .check: [claims[index].sum.way]
                    }
                let counted = Checksums.count(file, ways, progress)
                progress.state.withLock { $0.counted.append((index, counted)) }
            }
        }
        Task { [weak self] in
            while self?.look() == false { try? await Task.sleep(for: .milliseconds(60)) }
        }
    }

    /// Whether nothing more will come.
    private func look() -> Bool {
        let new = progress.state.withLock { state in
            let now = state
            state.counted = []
            return now
        }
        amount = (new.done, new.total)
        if beside.count != new.beside.count { beside = new.beside }
        for one in new.counted { counted[one.index] = one.counted }
        if !new.counted.isEmpty {
            isDone = !counted.contains { $0 == nil }
            updateLines()
        }
        return isDone || !progress.goOn.goesOn
    }

    func close() {
        progress.goOn.stop()
        onClose()
    }

    // MARK: What it means

    var isFine: Bool { isDone && counted.allSatisfy { $0?.problem.isEmpty == true } }

    var verdict: Verdict {
        guard isDone else {
            let (done, total) = amount
            return Verdict(
                text: total == 0
                    ? "Counting…" : "Counting, \(Texts.size(min(done, total))) of \(Texts.size(total))…",
                state: .waiting)
        }
        return purpose == .one ? judgeOne() : summary
    }

    /// The one that was typed, if it is one of this file.
    var isSame: Checksums.Way? {
        guard let wanted = Checksums.find(in: typed), counted[0]?.sums[wanted.way] == wanted else { return nil }
        return wanted.way
    }

    private func judgeOne() -> Verdict {
        guard let counted = counted[0] else { return Verdict() }
        guard counted.problem.isEmpty else { return Verdict(text: counted.problem, state: .bad) }
        if let wanted = Checksums.find(in: typed) {
            let name = wanted.way.title
            guard counted.sums[wanted.way] == wanted else {
                return Verdict(
                    text: "\(name) is different: this is another file, or it is damaged.", state: .bad)
            }
            let isOld = wanted.way == .md5 || wanted.way == .sha1
            return Verdict(
                text: isOld
                    ? "\(name) is the same: the file is complete. Somebody who wants to cheat could forge "
                        + "this old kind of checksum."
                    : "\(name) is the same: this is exactly that file.", state: .good)
        }
        if !typed.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            return Verdict(text: "This is no MD5, SHA-1, SHA-256 or SHA-512.", isWarning: true)
        }
        guard let first = beside.first else { return Verdict() }
        if let wrong = beside.first(where: { counted.sums[$0.sum.way] != $0.sum }) {
            return Verdict(
                text: "“\(wrong.list)” in this folder says something else: this is another file, or it is "
                    + "damaged.", state: .bad)
        }
        return Verdict(text: "It is what “\(first.list)” in this folder says.", state: .good)
    }

    private func updateLines() {
        switch purpose {
        case .one: break
        case .several: judgeSeveral()
        case .check: judgeList()
        }
    }

    private func name(_ path: String) -> String { inside(of: folder, path) ?? nameOf(path) }

    private func judgeSeveral() {
        var (firsts, counts): ([Checksums.Sum: Int], [Checksums.Sum: Int]) = ([:], [:])
        for sum in counted.compactMap({ $0?.sums[.sha256] }) { counts[sum, default: 0] += 1 }
        var (problems, same) = (0, 0)
        var lines: [Line] = []
        for (index, file) in files.enumerated() {
            var line = Line(id: index, name: name(file))
            if let counted = counted[index] {
                if let sum = counted.sums[.sha256] {
                    let isTwice = counts[sum, default: 0] > 1
                    line.state = isTwice ? .good : .plain
                    line.text = firsts[sum].map { "same as “\(lines[$0].name)”" } ?? sum.short
                    if isTwice { same += 1 }
                    if firsts[sum] == nil { firsts[sum] = index }
                } else {
                    (line.state, line.text) = (.bad, counted.problem)
                    problems += 1
                }
            }
            lines.append(line)
        }
        self.lines = lines
        let isPair = files.count == 2
        if problems > 0 {
            let text = problems == 1 ? "One file cannot be read." : "\(Texts.files(problems)) cannot be read."
            summary = Verdict(text: text, state: .bad)
        } else if firsts.count == 1 {
            summary = Verdict(
                text: isPair ? "Both files are the same." : "All \(Texts.files(files.count)) are the same.",
                state: .good)
        } else if same > 0 {
            summary = Verdict(
                text: "Some files are the same: \(Texts.count(same)) of \(Texts.count(files.count)) "
                    + "are there more than once.")
        } else {
            summary = Verdict(text: isPair ? "The files are different." : "All files are different.")
        }
    }

    private func judgeList() {
        var (missing, wrong) = (0, 0)
        lines = files.indices.map { index in
            var line = Line(id: index, name: claims[index].path)
            guard let counted = counted[index] else { return line }
            if counted.sums[claims[index].sum.way] == claims[index].sum {
                (line.state, line.text) = (.good, "right")
            } else if counted.isMissing {
                (line.state, line.text) = (.plain, "not there")
                missing += 1
            } else {
                (line.state, line.text) = (.bad, counted.problem.isEmpty ? "different" : counted.problem)
                wrong += 1
            }
            return line
        }
        let all = files.count
        var parts: [String] = []
        if wrong > 0 {
            parts.append(
                wrong == 1
                    ? "One file is damaged, or it is another one."
                    : "\(Texts.files(wrong)) are damaged, or they are others.")
        }
        if missing > 0 {
            parts.append(missing == 1 ? "One file is not there." : "\(Texts.files(missing)) are not there.")
        }
        if parts.isEmpty {
            parts.append(all == 1 ? "The file is right." : "All \(Texts.files(all)) are right.")
        } else if all > wrong + missing {
            parts.append("\(Texts.count(all - wrong - missing)) of \(Texts.count(all)) are right.")
        }
        summary = Verdict(
            text: parts.joined(separator: " "), state: wrong > 0 ? .bad : missing > 0 ? .plain : .good,
            isWarning: wrong == 0 && missing > 0)
    }

    // MARK: Taking them along

    /// A list with all of them, as other programs write it.
    var list: String {
        Checksums.list(
            of: zip(files, counted).compactMap { file, counted in
                (counted?.sums[.sha256]).map { Checksums.Claim(path: name(file), sum: $0) }
            })
    }

    func copy(_ way: Checksums.Way) {
        if let sum = counted[0]?.sums[way] { Clipboard.put(text: sum.digits) }
    }

    func copyAll() { Clipboard.put(text: list) }

    func save() {
        let (text, isOne) = (list, files.count == 1)
        close()
        onSave(text, isOne ? nameOf(files[0]) : "SHA256SUMS", isOne ? ".sha256" : "")
    }
}

struct ChecksumsSheet: View {
    @Bindable var model: ChecksumsModel
    @FocusState private var hasKeys: Bool

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text(model.title).font(.headline).lineLimit(1).truncationMode(.middle)
            if model.purpose == .one { sums } else { list }
            let verdict = model.verdict
            Text(verdict.text.isEmpty ? " " : verdict.text)
                .foregroundStyle(verdict.isWarning ? Color.orange : color(verdict.state))
                .fixedSize(horizontal: false, vertical: true)
                .monospacedDigit()
            HStack {
                if model.purpose != .check {
                    Button("Save as File") { model.save() }.disabled(!model.isFine)
                }
                if model.purpose == .several {
                    Button("Copy All") { model.copyAll() }.disabled(!model.isFine)
                }
                Spacer()
                Button("Close") { model.close() }.keyboardShortcut(.defaultAction)
            }
        }
        .padding(20)
        .frame(width: 560)
        .onAppear { hasKeys = true }
    }

    private var sums: some View {
        Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 10, verticalSpacing: 8) {
            ForEach(Checksums.Way.inOrder, id: \.self) { way in
                let sum = model.counted[0]?.sums[way]
                GridRow {
                    Text(way.title).foregroundStyle(.secondary)
                    Text(sum?.digits ?? (model.isDone ? "" : "…"))
                        .monospaced().lineLimit(1).truncationMode(.middle).textSelection(.enabled)
                        .foregroundStyle(model.isSame == way ? Color.green : Color.primary)
                        .frame(maxWidth: .infinity, alignment: .leading)
                    Button("Copy \(way.title)", systemImage: "doc.on.doc") { model.copy(way) }
                        .labelStyle(.iconOnly).buttonStyle(.borderless).disabled(sum == nil)
                        .help("Copy \(way.title)")
                }
            }
            GridRow {
                Text("Compare").foregroundStyle(.secondary)
                TextField("Paste the checksum from the page here", text: $model.typed)
                    .focused($hasKeys).gridCellColumns(2)
            }
        }
    }

    private var list: some View {
        ScrollView {
            LazyVStack(spacing: 0) {
                ForEach(model.lines) { line in
                    HStack(spacing: 8) {
                        Image(systemName: symbol(line.state)).foregroundStyle(color(line.state))
                            .frame(width: 18)
                        Text(line.name).lineLimit(1).truncationMode(.middle)
                        Spacer()
                        Text(line.text).lineLimit(1).truncationMode(.middle).foregroundStyle(color(line.state))
                    }
                    .frame(height: 24)
                }
            }
            .padding(.horizontal, 2)
        }
        .frame(height: CGFloat(min(max(model.lines.count, 1), 12)) * 24)
    }

    private func color(_ state: ChecksumsModel.State) -> Color {
        switch state {
        case .waiting, .plain: .secondary
        case .good: .green
        case .bad: .red
        }
    }

    private func symbol(_ state: ChecksumsModel.State) -> String {
        switch state {
        case .waiting, .plain: "doc"
        case .good: "checkmark.circle.fill"
        case .bad: "xmark.circle.fill"
        }
    }
}

extension MainWindowController {
    /// Of one file, of several, or of those that a list of checksums names.
    func showChecksums(_ files: [String]) {
        guard let first = files.first else { return }
        guard files.count == 1, Checksums.isList(first) else { return openChecksums(files, []) }
        Task { [weak self] in
            let claims = await Paths.inBackground { Checksums.readList(first) }
            guard let self, window?.attachedSheet == nil, isStarted else { return }
            let named = claims.map { $0.path.hasPrefix("/") ? $0.path : joined(parentOf(first), $0.path) }
            openChecksums(named.isEmpty ? files : named, claims)
        }
    }

    private func openChecksums(_ files: [String], _ claims: [Checksums.Claim]) {
        let (before, from) = (active.table.cursorPath, active.folder)
        let model = ChecksumsModel(files, from: from, claims: claims)
        let sheet = open(ChecksumsSheet(model: model), for: model)
        sheet.yesKeys = [Key("escape")].compactMap { $0 }
        sheet.onYes = { [weak model] in model?.close() }
        model.onSave = { [weak self] text, stem, ending in
            // The next sheet can only come when this one has gone.
            DispatchQueue.main.async { [weak self] in
                guard let self, let places = self.placesForNew(files) else { return }
                let folder = places.here.isEmpty ? places.there : files.count > 1 ? from : places.here
                self.save(text, in: folder, stem, ending, before)
            }
        }
        model.start()
    }

    private func save(_ text: String, in folder: String, _ stem: String, _ ending: String, _ before: String?) {
        Task { [weak self] in
            let saved = await Paths.inBackground {
                NewFile.write(Data(text.utf8), in: folder, stem: stem, ending: ending)
            }
            if saved.path.isEmpty {
                self?.showProblem("The File Could Not Be Written", saved.problem)
            } else {
                self?.tellMade([saved.path], before: before)
            }
        }
    }
}
