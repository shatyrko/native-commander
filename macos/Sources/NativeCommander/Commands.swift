import AppKit

/// Something the program can do. The menu bar, the toolbar, the keys and the list of all commands are made
/// from these.
@MainActor
final class Command {
    let id: String
    let title: String
    /// The name of a picture of the system.
    let symbol: String
    let usualKeys: [Key]
    fileprivate(set) var keys: [Key]
    fileprivate(set) var group = ""
    fileprivate let action: () -> Void

    var isPossible: () -> Bool = { true }
    /// Whether it would change something in an archive.
    private(set) var isForbidden: () -> Bool = { false }
    /// For commands that switch something on and off.
    var isOn: (() -> Bool)?
    /// A title that says more than the usual one, such as "Undo Copy of “photo.jpg”".
    var titleNow: (() -> String)?
    /// What a menu calls instead, if text fields know this command too, such as Copy.
    var selector: Selector?

    init(
        _ id: String, _ title: String, symbol: String = "", keys: String = "",
        action: @escaping () -> Void
    ) {
        self.id = id
        self.title = title
        self.symbol = symbol
        self.action = action
        usualKeys = keys.split(separator: " ").compactMap { Key(String($0)) }
        self.keys = usualKeys
    }

    func possible(_ check: @escaping () -> Bool) -> Command {
        isPossible = check
        return self
    }

    /// One more reason why this cannot be done now.
    func forbid(_ check: @escaping () -> Bool) {
        let before = isForbidden
        isForbidden = { before() || check() }
    }

    func on(_ check: @escaping () -> Bool) -> Command {
        isOn = check
        return self
    }

    func titled(_ title: @escaping () -> String) -> Command {
        titleNow = title
        return self
    }

    func through(_ selector: Selector) -> Command {
        self.selector = selector
        return self
    }

    var image: NSImage? {
        symbol.isEmpty
            ? nil : NSImage(systemSymbolName: symbol, accessibilityDescription: title)
    }
}

@MainActor
final class Commands {
    /// One menu of the menu bar. Nothing between two commands is a line.
    struct Group {
        let title: String
        fileprivate(set) var commands: [Command?]
    }

    private(set) var groups: [Group] = []
    /// While a question is open, nothing else can be done.
    var isBlocked: () -> Bool = { false }
    private var byID: [String: Command] = [:]
    private var byKey: [Key: Command] = [:]

    /// To the end of this menu, which is made if it is not there yet.
    func add(_ title: String, _ commands: [Command?]) {
        if let index = groups.firstIndex(where: { $0.title == title }) {
            groups[index].commands += commands
        } else {
            groups.append(Group(title: title, commands: commands))
        }
        for command in commands.compactMap({ $0 }) {
            assert(byID[command.id] == nil, "two commands are called \(command.id)")
            command.group = title
            byID[command.id] = command
        }
        updateKeys()
    }

    var all: [Command] { groups.flatMap { $0.commands.compactMap { $0 } } }

    subscript(id: String) -> Command? { byID[id] }

    /// Keys that differ from the usual ones.
    func use(_ keys: [String: [String]]) {
        for command in all {
            command.keys = keys[command.id]?.compactMap(Key.init) ?? command.usualKeys
        }
        updateKeys()
    }

    private func updateKeys() {
        byKey = [:]
        for command in all {
            for key in command.keys where byKey[key] == nil { byKey[key] = command }
        }
    }

    func command(for key: Key) -> Command? { byKey[key] }

    func isPossible(_ command: Command) -> Bool {
        !isBlocked() && command.isPossible() && !command.isForbidden()
    }

    /// False if the command cannot do anything now.
    @discardableResult
    func run(_ id: String) -> Bool {
        byID[id].map(run) ?? false
    }

    @discardableResult
    func run(_ command: Command) -> Bool {
        guard isPossible(command) else { return false }
        command.action()
        return true
    }
}

/// A menu item that runs a command.
@MainActor
final class CommandItem: NSMenuItem {
    let command: Command
    private let commands: Commands

    /// `inMenuBar`: with its key, and through the responder chain where text fields know it too.
    init(_ command: Command, in commands: Commands, inMenuBar: Bool = false) {
        self.command = command
        self.commands = commands
        super.init(title: command.title, action: nil, keyEquivalent: "")
        if inMenuBar, let selector = command.selector {
            action = selector
        } else {
            target = self
            action = #selector(run(_:))
        }
        // Menus have pictures since macOS 26. Before that they would look foreign.
        if #available(macOS 26, *) { image = command.image }
        if inMenuBar, let key = command.keys.first(where: \.worksEverywhere) {
            keyEquivalent = key.menuEquivalent
            keyEquivalentModifierMask = key.modifiers
        }
    }

    @available(*, unavailable)
    required init(coder: NSCoder) {
        fatalError("menus are made in code")
    }

    @objc private func run(_ sender: Any?) {
        commands.run(command)
    }
}

extension CommandItem: NSMenuItemValidation {
    func validateMenuItem(_ menuItem: NSMenuItem) -> Bool {
        update()
        return commands.isPossible(command)
    }

    func update() {
        title = command.titleNow?() ?? command.title
        state = command.isOn?() == true ? .on : .off
    }
}
