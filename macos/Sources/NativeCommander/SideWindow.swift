import AppKit

/// A window of its own beside the one with the files, such as the settings. The commands for files rest
/// while it has the keys.
@MainActor
class SideWindow: NSWindow {
    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        if let key = Key(event), key.name == "w", key.modifiers == .command {
            performClose(nil)
            return true
        }
        return super.performKeyEquivalent(with: event)
    }

    override func cancelOperation(_ sender: Any?) { performClose(sender) }
}
