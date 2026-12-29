import AppKit

/// The menu bar. Without it an app has no Quit, no Close, and no Copy and Paste in text fields.
@MainActor
enum MainMenu {
    static func make(appName: String) -> NSMenu {
        let bar = NSMenu()
        bar.addItem(
            submenu(appName) { menu in
                menu.addItem(
                    withTitle: "About \(appName)",
                    action: #selector(NSApplication.orderFrontStandardAboutPanel(_:)),
                    keyEquivalent: "")
                menu.addItem(.separator())
                menu.addItem(
                    withTitle: "Hide \(appName)", action: #selector(NSApplication.hide(_:)),
                    keyEquivalent: "h")
                let others = menu.addItem(
                    withTitle: "Hide Others",
                    action: #selector(NSApplication.hideOtherApplications(_:)), keyEquivalent: "h")
                others.keyEquivalentModifierMask = [.command, .option]
                menu.addItem(
                    withTitle: "Show All",
                    action: #selector(NSApplication.unhideAllApplications(_:)),
                    keyEquivalent: "")
                menu.addItem(.separator())
                menu.addItem(
                    withTitle: "Quit \(appName)", action: #selector(NSApplication.terminate(_:)),
                    keyEquivalent: "q")
            })
        bar.addItem(
            submenu("File") { menu in
                menu.addItem(
                    withTitle: "Close", action: #selector(NSWindow.performClose(_:)),
                    keyEquivalent: "w")
            })
        bar.addItem(
            submenu("Edit") { menu in
                menu.addItem(
                    withTitle: "Cut", action: #selector(NSText.cut(_:)), keyEquivalent: "x")
                menu.addItem(
                    withTitle: "Copy", action: #selector(NSText.copy(_:)), keyEquivalent: "c")
                menu.addItem(
                    withTitle: "Paste", action: #selector(NSText.paste(_:)), keyEquivalent: "v")
                menu.addItem(
                    withTitle: "Select All", action: #selector(NSText.selectAll(_:)),
                    keyEquivalent: "a")
                menu.addItem(.separator())
                menu.addItem(
                    withTitle: "Filter", action: #selector(MainWindowController.focusFilter(_:)),
                    keyEquivalent: "f")
            })
        let window = submenu("Window") { menu in
            menu.addItem(
                withTitle: "Minimize", action: #selector(NSWindow.performMiniaturize(_:)),
                keyEquivalent: "m")
            menu.addItem(
                withTitle: "Zoom", action: #selector(NSWindow.performZoom(_:)), keyEquivalent: "")
        }
        bar.addItem(window)
        NSApplication.shared.windowsMenu = window.submenu
        return bar
    }

    private static func submenu(_ title: String, fill: (NSMenu) -> Void) -> NSMenuItem {
        let menu = NSMenu(title: title)
        fill(menu)
        let item = NSMenuItem(title: title, action: nil, keyEquivalent: "")
        item.submenu = menu
        return item
    }
}
