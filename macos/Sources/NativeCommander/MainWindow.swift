import AppKit

/// The window with the keys that are in no menu.
@MainActor
final class MainWindow: NSWindow {
    weak var commands: Commands?

    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        guard let commands, let key = Key(event) else { return super.performKeyEquivalent(with: event) }
        if let text = firstResponder as? NSTextView, text.isEditable {
            // In a text these keys go through the text, although the menu bar has other plans for them.
            let moves = ["left", "right", "up", "down", "delete", "forwarddelete"].contains(key.name)
            if moves, key.modifiers.contains(.command) {
                text.keyDown(with: event)
                return true
            }
            return super.performKeyEquivalent(with: event)
        }
        if super.performKeyEquivalent(with: event) { return true }
        // The first key of a command is in the menu bar, which comes next. The menu bar only knows signs,
        // and the key above Tab gives another one with every alphabet.
        guard key.worksEverywhere, let command = commands.command(for: key),
            key.text == "ctrl+`" || command.keys.first(where: \.worksEverywhere) != key
        else { return false }
        return commands.run(command)
    }
}

/// A window that comes out of the title bar and asks something. It can have a key that means yes, so that
/// F5 opens the plan of a copy and F5 again starts it.
@MainActor
final class SheetWindow: NSWindow {
    var yesKeys: [Key] = []
    var onYes: () -> Void = {}

    func end() { sheetParent?.endSheet(self) }

    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        if let key = Key(event), yesKeys.contains(key) {
            onYes()
            return true
        }
        return super.performKeyEquivalent(with: event)
    }

    override func keyDown(with event: NSEvent) {
        if !performKeyEquivalent(with: event) { super.keyDown(with: event) }
    }
}
