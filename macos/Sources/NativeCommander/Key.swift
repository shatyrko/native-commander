import AppKit

/// A key with the keys held down beside it, such as "shift+cmd+n", "f5" or "space". That is also how it is
/// written in the settings.
struct Key: Hashable {
    /// A letter in its small form, a sign, or one of the names below.
    let name: String
    private let flags: UInt

    var modifiers: NSEvent.ModifierFlags { .init(rawValue: flags) }

    private static let watched: NSEvent.ModifierFlags = [.control, .option, .shift, .command]
    private static let order: [(flag: NSEvent.ModifierFlags, name: String, symbol: String)] = [
        (.control, "ctrl", "⌃"), (.option, "opt", "⌥"), (.shift, "shift", "⇧"),
        (.command, "cmd", "⌘"),
    ]
    /// The name, what a menu wants for it, and how macOS shows it.
    private static let special: [(name: String, code: Int, symbol: String)] = [
        ("up", NSUpArrowFunctionKey, "↑"), ("down", NSDownArrowFunctionKey, "↓"),
        ("left", NSLeftArrowFunctionKey, "←"), ("right", NSRightArrowFunctionKey, "→"),
        ("home", NSHomeFunctionKey, "↖"), ("end", NSEndFunctionKey, "↘"),
        ("pageup", NSPageUpFunctionKey, "⇞"), ("pagedown", NSPageDownFunctionKey, "⇟"),
        ("forwarddelete", NSDeleteFunctionKey, "⌦"), ("insert", NSInsertFunctionKey, "Ins"),
        ("delete", 0x7F, "⌫"), ("tab", 0x09, "⇥"), ("return", 0x0D, "↩"), ("enter", 0x03, "⌅"),
        ("escape", 0x1B, "⎋"), ("space", 0x20, "Space"),
    ]

    private init(name: String, modifiers: NSEvent.ModifierFlags) {
        self.name = name
        flags = modifiers.intersection(Self.watched).rawValue
    }

    init?(_ text: String) {
        // The key itself may be a plus.
        var parts = text.split(separator: "+", omittingEmptySubsequences: false).map(String.init)
        if text == "+" || text.hasSuffix("++") {
            parts = parts.dropLast(2) + ["+"]
        }
        guard let name = parts.popLast(), !name.isEmpty else { return nil }
        var modifiers: NSEvent.ModifierFlags = []
        for part in parts {
            guard let known = Self.order.first(where: { $0.name == part }) else { return nil }
            modifiers.insert(known.flag)
        }
        self.init(name: name, modifiers: modifiers)
    }

    init?(_ event: NSEvent) {
        guard event.type == .keyDown else { return nil }
        let held = event.modifierFlags.intersection(Self.watched)
        // With Command, the keyboards of other alphabets give Latin letters, and that is what a shortcut
        // is written with.
        let text = event.characters(byApplyingModifiers: held.contains(.command) ? .command : [])
        guard let sign = text?.unicodeScalars.first else { return nil }
        let code = Int(sign.value)
        let name: String
        if let known = Self.special.first(where: { $0.code == code }) {
            name = known.name
        } else if code == 0x08 {
            name = "delete"
        } else if code == 0x19 {
            name = "tab"
        } else if (NSF1FunctionKey...NSF20FunctionKey).contains(code) {
            name = "f\(code - NSF1FunctionKey + 1)"
        } else if code > 0x20, !(0xF700...0xF8FF).contains(code) {
            name = String(sign).lowercased()
        } else {
            return nil
        }
        self.init(name: name, modifiers: held)
    }

    /// As it is written in the settings.
    var text: String {
        (Self.order.filter { modifiers.contains($0.flag) }.map(\.name) + [name])
            .joined(separator: "+")
    }

    /// As macOS shows it in menus.
    var symbols: String {
        let key = Self.special.first { $0.name == name }?.symbol ?? name.uppercased()
        return Self.order.filter { modifiers.contains($0.flag) }.map(\.symbol).joined() + key
    }

    /// The number of a key such as F5.
    private var functionNumber: Int? {
        name.count > 1 && name.hasPrefix("f") ? Int(name.dropFirst()) : nil
    }

    /// Such a key can be used while the keyboard belongs to something else than a list of files.
    var worksEverywhere: Bool {
        functionNumber != nil || !modifiers.isDisjoint(with: [.control, .option, .command])
    }

    /// The key alone, as a menu wants it.
    var menuEquivalent: String {
        let code =
            functionNumber.map { NSF1FunctionKey + $0 - 1 }
            ?? Self.special.first { $0.name == name }.map { $0.name == "delete" ? 0x08 : $0.code }
        return code.flatMap { Unicode.Scalar(UInt32($0)) }.map { String($0) } ?? name
    }
}
