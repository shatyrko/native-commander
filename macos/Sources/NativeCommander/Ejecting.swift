import AppKit
import CNativeCommander
import SwiftUI

/// A program that uses something on a disk.
struct DiskUser: Sendable, Equatable, Identifiable {
    enum Whose: UInt8 {
        case other, ours, started
    }

    let name: String
    let processes: Int
    let whose: Whose

    var id: String { "\(whose.rawValue) \(name)" }
    @MainActor
    var title: String {
        switch whose {
        case .other: name
        case .ours: "\(MainWindowController.appName) itself"
        case .started: "\(name), started in a terminal here"
        }
    }

    /// Asks every program, which can take a tenth of a second.
    static func all(on mounted: String) -> [DiskUser] {
        let mounted = Array(mounted.utf8)
        guard let found = nc_who_holds(mounted, mounted.count) else { return [] }
        defer { nc_holders_free(found) }
        return UnsafeBufferPointer(start: found.pointee.holders, count: found.pointee.count).map { holder in
            let name = UnsafeBufferPointer(start: holder.name.bytes, count: holder.name.length)
            return DiskUser(
                name: String(decoding: name, as: UTF8.self), processes: holder.process_count,
                whose: Whose(rawValue: holder.whose) ?? .other)
        }
    }
}

/// Which programs keep a disk from being ejected. It looks again every second, and as soon as nobody uses
/// the disk any more it asks for the next try by itself.
@MainActor
@Observable
final class EjectModel {
    let name: String
    let mounted: String
    private(set) var users: [DiskUser] = []
    private(set) var isTrying = false
    /// Whether anybody was found since the last try.
    @ObservationIgnored private var hasSeen = false
    @ObservationIgnored private var watch: Task<Void, Never>?
    @ObservationIgnored private let ask: @Sendable (String) -> [DiskUser]
    @ObservationIgnored var onTry: () -> Void = {}
    @ObservationIgnored var onEnd: () -> Void = {}

    init(
        _ name: String, _ mounted: String,
        ask: @escaping @Sendable (String) -> [DiskUser] = { DiskUser.all(on: $0) }
    ) {
        (self.name, self.mounted, self.ask) = (name, mounted, ask)
    }

    func start(every pause: Duration = .seconds(1)) {
        watch = Task { [weak self] in
            while !Task.isCancelled {
                guard let self else { return }
                await look()
                try? await Task.sleep(for: pause)
            }
        }
    }

    private func look() async {
        guard !isTrying else { return }
        let (ask, mounted) = (ask, mounted)
        let now = await Paths.inBackground { ask(mounted) }
        guard !isTrying, !Task.isCancelled else { return }
        hasSeen = hasSeen || !now.isEmpty
        if users != now { users = now }
        if hasSeen, now.isEmpty { tryAgain() }
    }

    func tryAgain() {
        guard !isTrying else { return }
        isTrying = true
        onTry()
    }

    /// The next try did not work either.
    func stillInUse() {
        (isTrying, hasSeen) = (false, false)
    }

    func end() {
        watch?.cancel()
        watch = nil
        onEnd()
    }
}

struct EjectSheet: View {
    let model: EjectModel

    private static let mostShown = 6

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("“\(model.name)” Is Still in Use").font(.headline)
            Text(
                model.users.isEmpty
                    ? "Some program uses it, but macOS does not say which one. Close what has files of it open "
                        + "and try again."
                    : "Close its files in these programs. As soon as nobody uses it any more, it is ejected "
                        + "by itself."
            )
            .foregroundStyle(.secondary)
            if !model.users.isEmpty {
                VStack(alignment: .leading, spacing: 6) {
                    ForEach(model.users.prefix(Self.mostShown)) { Text($0.title).fontWeight(.medium) }
                    if model.users.count > Self.mostShown {
                        Text("And \(model.users.count - Self.mostShown) more").foregroundStyle(.secondary)
                    }
                }
            }
            HStack {
                if model.isTrying { ProgressView().controlSize(.small) }
                Spacer()
                Button("Leave It In") { model.end() }.keyboardShortcut(.cancelAction)
                Button("Try Again") { model.tryAgain() }.keyboardShortcut(.defaultAction)
                    .disabled(model.isTrying)
            }
        }
        .fixedSize(horizontal: false, vertical: true)
        .padding(20)
        .frame(width: 460)
    }
}

extension MainWindowController {
    func eject(_ name: String, _ path: String) {
        // A shell that waits in a folder of this disk would keep it in use, and needs a moment to leave.
        let isLeaving = terminal.leave(disk: path, to: NSHomeDirectory())
        Task { [weak self] in
            if isLeaving { try? await Task.sleep(for: .milliseconds(400)) }
            self?.tryEject(name, path)
        }
    }

    private func tryEject(_ name: String, _ path: String) {
        Volumes.eject(path) { [weak self] problem in self?.ejected(name, path, problem) }
    }

    /// What became of the wish to eject a disk. Nothing means that it worked.
    func ejected(_ name: String, _ path: String, _ problem: Volumes.Problem?) {
        switch problem {
        case nil:
            ejecting?.end()
            panes.forEach { $0.leave(disk: path) }
        case .inUse where ejecting?.mounted == path:
            ejecting?.stillInUse()
        case .inUse where window?.attachedSheet == nil:
            let model = EjectModel(name, path)
            ejecting = model
            let sheet = present(EjectSheet(model: model))
            model.onTry = { [weak self] in self?.tryEject(name, path) }
            model.onEnd = { [weak self, weak sheet] in
                sheet?.end()
                self?.ejecting = nil
                self?.active.takeKeys()
            }
            model.start()
        case .inUse(let reason), .other(let reason):
            ejecting?.end()
            showProblem("“\(name)” Could Not Be Ejected", reason)
        }
    }
}
