import AppKit
import NetFS
import SwiftUI

/// A server that is kept in the sidebar.
struct Server: Codable, Equatable {
    /// Such as smb://me@attic/films, and never with a password.
    var address: String
    /// Empty for the one that follows from the address.
    var name = ""

    var title: String { name.isEmpty ? Servers.name(of: address) : name }
}

/// Folders of other computers. macOS connects them: it asks for the name, the password and the shared folder
/// in its own window, keeps the password in the keychain, and shows the server as a disk. So everything else
/// works as on any other disk.
enum Servers {
    struct Problem: Error, Equatable { let message: String }

    enum Outcome: Sendable {
        /// Where the shared folders are now. Empty if they were there before and macOS does not say where.
        case connected([String])
        case cancelled
        case failed(String)
    }

    // MARK: Addresses

    /// The name that macOS has for each kind.
    private static let schemes = [
        "smb": "smb", "cifs": "smb", "http": "http", "https": "https", "dav": "http", "davs": "https",
        "nfs": "nfs", "afp": "afp", "ftp": "ftp",
    ]
    private static let port = CodeReader.pattern("^(.*[^:]|\\[.*\\]):(\\d+)$")

    /// The address in the way in which it is kept. What says nothing about its kind is a Windows share.
    static func understood(_ typed: String) throws(Problem) -> String {
        var text = typed.trimmingCharacters(in: .whitespacesAndNewlines)
        if text.isEmpty { throw Problem(message: "The address is missing.") }
        if text.hasPrefix("\\\\") { text = "smb://" + text.dropFirst(2).replacingOccurrences(of: "\\", with: "/") }

        var scheme = "smb"
        let isWhole = text.contains("://")
        if let colon = text.range(of: "://") {
            let wanted = text[..<colon.lowerBound].lowercased()
            if ["sftp", "ssh", "scp"].contains(wanted) { throw noSSH }
            guard let known = schemes[wanted] else {
                throw Problem(message: "Addresses with “\(wanted)://” cannot be connected.")
            }
            scheme = known
            text = String(text[colon.upperBound...])
        } else if let colon = text.range(of: ":/") {
            // attic:/films is the way of NFS, and me@attic:/films the one of ssh.
            if text[..<colon.lowerBound].contains("@") { throw noSSH }
            scheme = "nfs"
            text.replaceSubrange(colon, with: "/")
        } else {
            text = text.replacingOccurrences(of: "\\", with: "/")
        }

        let slash = text.firstIndex(of: "/") ?? text.endIndex
        var (host, path) = (String(text[..<slash]), String(text[slash...]))
        var parts = URLComponents()
        parts.scheme = scheme
        if let at = host.lastIndex(of: "@") {
            // Whoever types a password here gets asked for it later, because it must not be kept.
            let user = String(host[..<at].prefix { $0 != ":" })
            if !user.isEmpty { parts.user = user.removingPercentEncoding ?? user }
            host = String(host[host.index(after: at)...])
        }
        let all = NSRange(location: 0, length: (host as NSString).length)
        if let match = port.firstMatch(in: host, range: all) {
            let number = Int((host as NSString).substring(with: match.range(at: 2))) ?? 0
            guard 1...65535 ~= number else {
                throw Problem(message: "The port has to be a number up to 65535.")
            }
            parts.port = number
            host = (host as NSString).substring(with: match.range(at: 1))
        }
        let isName = !host.isEmpty && !host.contains { $0.isWhitespace || "%?#\"<>".contains($0) }
        guard isName else { throw Problem(message: "The name of the server is missing or cannot be a name.") }
        parts.host = host
        // Something copied from a browser is encoded already.
        if isWhole { path = path.removingPercentEncoding ?? path }
        while path.hasSuffix("/") { path.removeLast() }
        parts.path = path
        guard let address = parts.string, parts.url != nil else {
            throw Problem(message: "This cannot be the address of a server.")
        }
        return address
    }

    private static let noSSH = Problem(
        message: "macOS cannot show an SFTP server as a folder. The terminal reaches it with ssh.")

    static func name(of address: String) -> String {
        guard let parts = URLComponents(string: address), let host = parts.host, !host.isEmpty else {
            return address
        }
        guard let last = parts.path.split(separator: "/").last else { return host }
        return "\(last) on \(host)"
    }

    /// Whether a disk is what the address leads to. `mounted` is the address that macOS has for it.
    static func isSame(_ address: String, mounted: String) -> Bool {
        guard let one = URLComponents(string: address), let other = URLComponents(string: mounted) else {
            return false
        }
        func family(_ scheme: String?) -> String { scheme.map { $0.hasPrefix("http") ? "http" : $0 } ?? "" }
        // Whoever found it in the Finder has it under the name with which it calls itself in the network.
        func plain(_ host: String?) -> String {
            var host = (host ?? "").lowercased()
            for ending in [".", "._smb._tcp.local", "._afpovertcp._tcp.local", ".local"] {
                if host.hasSuffix(ending) { host.removeLast(ending.count) }
            }
            return host
        }
        func names(_ parts: URLComponents) -> [String] {
            parts.path.split(separator: "/").map { family(parts.scheme) == "smb" ? $0.lowercased() : String($0) }
        }
        guard family(one.scheme) == family(other.scheme), plain(one.host) == plain(other.host) else { return false }
        // Without a shared folder, every one of this server is meant.
        return names(one).isEmpty || names(one) == names(other)
    }

    // MARK: Connecting

    /// macOS shows its own windows, and one of them can stop it.
    static func connect(_ address: URL, done: @escaping @MainActor (Outcome) -> Void) {
        let queue = DispatchQueue.global(qos: .userInitiated)
        let status = NetFSMountURLAsync(address as CFURL, nil, nil, nil, nil, nil, nil, queue) { status, _, points in
            let new = outcome(status, (points as? [String]) ?? [])
            Task { @MainActor in done(new) }
        }
        if status != 0 {
            let new = outcome(status, [])
            Task { @MainActor in done(new) }
        }
    }

    static func outcome(_ status: Int32, _ places: [String]) -> Outcome {
        switch status {
        case 0, EEXIST: .connected(places)
        case ECANCELED, Int32(userCanceledErr): .cancelled
        // These are in no list of errors that a program could ask.
        case -5045: .failed("The password has to be changed first.")
        case -5046: .failed("The password does not follow the rules of the server.")
        case -5996: .failed("The server and macOS have no common version of this protocol.")
        case -5997: .failed("The server and macOS have no common way to sign in.")
        case -5998: .failed("The server has no shared folders for you.")
        case -5999, -5023: .failed("The server does not let this person in.")
        case ENOENT: .failed("The server has no shared folder with this name.")
        case EAUTH, EACCES, EPERM: .failed("The server does not let this person in.")
        case EHOSTUNREACH, EHOSTDOWN, ETIMEDOUT, ENETUNREACH, ENETDOWN, ECONNREFUSED:
            .failed("The server cannot be reached. Is it on, and in the same network?")
        case 1...: .failed(String(cString: strerror(status)) + ".")
        default: .failed("macOS could not connect it (\(status)).")
        }
    }
}

/// What a person types about a server.
@MainActor
@Observable
final class ConnectModel: SheetModel {
    var address: String { didSet { if address != oldValue { problem = "" } } }
    var name: String
    var isKept = true
    /// Why this address cannot be connected.
    var problem: String
    @ObservationIgnored var onClose: @MainActor () -> Void = {}
    @ObservationIgnored var onConnect: @MainActor (Server, _ isKept: Bool) -> Void = { _, _ in }

    init(_ server: Server?, problem: String) {
        address = server?.address ?? ""
        name = server?.name ?? ""
        self.problem = problem
    }

    func connect() {
        do throws(Servers.Problem) {
            let server = Server(
                address: try Servers.understood(address), name: name.trimmingCharacters(in: .whitespaces))
            onClose()
            onConnect(server, isKept)
        } catch {
            problem = error.message
        }
    }
}

struct ConnectSheet: View {
    @Bindable var model: ConnectModel
    @FocusState private var hasKeys: Bool

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("Connect to Server").font(.headline)
            TextField("Address", text: $model.address, prompt: Text(verbatim: "attic/films")).focused($hasKeys)
                .onSubmit { model.connect() }
            if model.problem.isEmpty {
                Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 10, verticalSpacing: 3) {
                    kind("Windows, NAS or Mac", "attic/films")
                    kind("WebDAV, such as Nextcloud", "https://cloud.example/remote.php/dav/files/me")
                    kind("NFS", "attic:/films")
                }
                .font(.callout).foregroundStyle(.secondary)
            } else {
                Text(model.problem).font(.callout).foregroundStyle(.red)
                    .fixedSize(horizontal: false, vertical: true)
            }
            Toggle("Keep it in the sidebar", isOn: $model.isKept)
            TextField("Name", text: $model.name, prompt: Text("Name in the sidebar, if you want another one"))
                .disabled(!model.isKept)
            HStack {
                Spacer()
                Button("Cancel") { model.onClose() }.keyboardShortcut(.cancelAction)
                Button("Connect") { model.connect() }.keyboardShortcut(.defaultAction)
                    .disabled(model.address.trimmingCharacters(in: .whitespaces).isEmpty)
            }
        }
        .labelsHidden()
        .padding(20)
        .frame(width: 480)
        .onAppear { hasKeys = true }
    }

    private func kind(_ name: String, _ example: String) -> some View {
        GridRow {
            Text(name)
            Text(verbatim: example).monospaced().lineLimit(1)
        }
    }
}

extension MainWindowController {
    func askForServer(_ server: Server? = nil, problem: String = "") {
        guard window?.attachedSheet == nil else { return }
        let model = ConnectModel(server, problem: problem)
        model.onConnect = { [weak self] server, isKept in
            if isKept { self?.keep(server) }
            self?.connect(server)
        }
        _ = open(ConnectSheet(model: model), for: model)
    }

    func keep(_ server: Server) {
        if let index = store.settings.servers.firstIndex(where: { $0.address == server.address }) {
            if !server.name.isEmpty { store.settings.servers[index].name = server.name }
        } else {
            store.settings.servers.append(server)
        }
    }

    /// Connects it if it is not there, and opens it in the pane.
    func connect(_ server: Server) {
        guard let address = URL(string: server.address), connecting.insert(server.address).inserted else { return }
        bar.say("Connecting to “\(server.title)”…")
        connectServer(address) { [weak self] in self?.connected(server, $0) }
    }

    private func connected(_ server: Server, _ outcome: Servers.Outcome) {
        connecting.remove(server.address)
        switch outcome {
        case .cancelled: bar.say("“\(server.title)” is not connected")
        case .failed(let reason): askForServer(server, problem: reason)
        case .connected(let places):
            Task { [weak self] in
                guard let self else { return }
                await sidebar.look()
                guard let place = places.first ?? sidebar.disk(of: server)?.path else {
                    return askForServer(server, problem: "It is connected, but macOS does not say where it is.")
                }
                bar.say("“\(server.title)” is connected")
                makeTerminalLarge(false)
                active.open(place)
            }
        }
    }

    /// Of a server that is kept or connected.
    func serverMenu(_ entry: Sidebar.Entry, _ server: Server) -> NSMenu {
        let menu = NSMenu()
        let path = entry.path
        if path.isEmpty {
            menu.addItem(item("Connect", "network") { [weak self] in self?.connect(server) })
        } else {
            menu.addItem(item("Open") { [weak self] in self?.active.open(path) })
            menu.addItem(item("Open in New Tab") { [weak self] in self?.active.newTab(path) })
            menu.addItem(item("Open in Other Pane") { [weak self] in self?.other.open(path) })
        }
        menu.addItem(item("Copy Address") { Clipboard.put(text: server.address) })
        if !path.isEmpty {
            menu.addItem(item("Disconnect", "eject") { [weak self] in self?.sidebar.eject(entry) })
        }
        menu.addItem(.separator())
        let address = server.address
        guard store.settings.servers.contains(where: { $0.address == address }) else {
            menu.addItem(item("Keep in Sidebar") { [weak self] in self?.keep(server) })
            return menu
        }
        menu.addItem(
            item("Rename in Sidebar…") { [weak self] in
                self?.ask(
                    "Rename in Sidebar", "The server itself keeps its name.", text: server.title, button: "Rename"
                ) { [weak self] name in
                    let servers = self?.store.settings.servers ?? []
                    guard let index = servers.firstIndex(where: { $0.address == address }) else { return }
                    self?.store.settings.servers[index].name = name.trimmingCharacters(in: .whitespaces)
                }
            })
        menu.addItem(
            item("Remove from Sidebar") { [weak self] in
                self?.store.settings.servers.removeAll { $0.address == address }
            })
        return menu
    }
}
