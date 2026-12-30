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

    /// Where these keys are. That is the same on every keyboard, and the signs that they give are not: for
    /// some questions macOS answers with an old control sign, which is even the same for all F keys.
    static let places: [UInt16: String] = [
        36: "return", 48: "tab", 49: "space", 51: "delete", 53: "escape", 76: "enter", 114: "insert",
        115: "home", 116: "pageup", 117: "forwarddelete", 119: "end", 121: "pagedown", 123: "left",
        124: "right", 125: "down", 126: "up", 122: "f1", 120: "f2", 99: "f3", 118: "f4", 96: "f5",
        97: "f6", 98: "f7", 100: "f8", 101: "f9", 109: "f10", 103: "f11", 111: "f12", 105: "f13",
        107: "f14", 113: "f15", 106: "f16", 64: "f17", 79: "f18", 80: "f19", 90: "f20",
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
        guard let name = parts.popLast(), name.count == 1 || Self.places.values.contains(name) else {
            return nil
        }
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
        if let name = Self.places[event.keyCode] {
            self.init(name: name, modifiers: held)
            return
        }
        // The key above Tab, or the one beside the left Shift. It opens the terminal, and with other
        // alphabets it gives a letter.
        if held == .control, event.keyCode == 50 || event.keyCode == 10 {
            self.init(name: "`", modifiers: held)
            return
        }
        // With Command, the keyboards of other alphabets give Latin letters, and that is what a shortcut
        // is written with.
        let text = event.characters(byApplyingModifiers: held.contains(.command) ? .command : [])
        guard let sign = text?.unicodeScalars.first, sign.value > 0x20, sign.value != 0x7F,
            !(0xF700...0xF8FF).contains(sign.value)
        else { return nil }
        self.init(name: String(sign).lowercased(), modifiers: held)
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
