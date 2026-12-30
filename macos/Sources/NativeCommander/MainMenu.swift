import AppKit

/// The menu bar: what every program on the Mac has, with the commands of this one in it.
@MainActor
enum MainMenu {
    static func make(appName: String, commands: Commands, workspaces: NSMenu) -> NSMenu {
        let bar = NSMenu()
        let app = NSApplication.shared
        bar.addItem(
            submenu(appName) { menu in
                add("About \(appName)", #selector(NSApplication.orderFrontStandardAboutPanel(_:)), to: menu)
                menu.addItem(.separator())
                if let settings = commands["app.settings"] {
                    menu.addItem(CommandItem(settings, in: commands, inMenuBar: true))
                }
                menu.addItem(.separator())
                let services = submenu("Services") { _ in }
                app.servicesMenu = services.submenu
                menu.addItem(services)
                menu.addItem(.separator())
                add("Hide \(appName)", #selector(NSApplication.hide(_:)), "h", to: menu)
                add(
                    "Hide Others", #selector(NSApplication.hideOtherApplications(_:)), "h",
                    [.command, .option], to: menu)
                add("Show All", #selector(NSApplication.unhideAllApplications(_:)), to: menu)
                menu.addItem(.separator())
                add("Quit \(appName)", #selector(NSApplication.terminate(_:)), "q", to: menu)
            })
        for group in commands.groups where group.title != appName {
            bar.addItem(
                submenu(group.title) { menu in
                    for command in group.commands {
                        guard let command else {
                            menu.addItem(.separator())
                            continue
                        }
                        menu.addItem(CommandItem(command, in: commands, inMenuBar: true))
                    }
                    if group.title == "Panes" {
                        let item = NSMenuItem(title: "Workspaces", action: nil, keyEquivalent: "")
                        workspaces.supermenu?.items.first { $0.submenu === workspaces }?.submenu = nil
                        item.submenu = workspaces
                        menu.addItem(item)
                    }
                    if group.title == "View" {
                        menu.addItem(.separator())
                        add(
                            "Customize Toolbar…",
                            #selector(NSWindow.runToolbarCustomizationPalette(_:)), to: menu)
                        add(
                            "Enter Full Screen", #selector(NSWindow.toggleFullScreen(_:)), "f",
                            [.command, .control], to: menu)
                    }
                })
        }
        let window = submenu("Window") { menu in
            add("Minimize", #selector(NSWindow.performMiniaturize(_:)), "m", to: menu)
            add("Zoom", #selector(NSWindow.performZoom(_:)), to: menu)
            menu.addItem(.separator())
            add("Bring All to Front", #selector(NSApplication.arrangeInFront(_:)), to: menu)
        }
        bar.addItem(window)
        app.windowsMenu = window.submenu
        // macOS puts a search for menu items at the top of this one.
        let help = submenu("Help") { menu in
            for id in ["app.palette", "app.keys"] {
                if let command = commands[id] {
                    menu.addItem(CommandItem(command, in: commands, inMenuBar: true))
                }
            }
        }
        bar.addItem(help)
        app.helpMenu = help.submenu
        return bar
    }

    private static func add(
        _ title: String, _ action: Selector, _ key: String = "",
        _ modifiers: NSEvent.ModifierFlags = .command, to menu: NSMenu
    ) {
        let item = menu.addItem(withTitle: title, action: action, keyEquivalent: key)
        item.keyEquivalentModifierMask = modifiers
    }

    private static func submenu(_ title: String, fill: (NSMenu) -> Void) -> NSMenuItem {
        let menu = NSMenu(title: title)
        fill(menu)
        let item = NSMenuItem(title: title, action: nil, keyEquivalent: "")
        item.submenu = menu
        return item
    }
}

/// A menu that is made anew each time before it opens.
@MainActor
final class FillingMenu: NSMenu, NSMenuDelegate {
    private let fill: @MainActor (NSMenu) -> Void

    init(_ fill: @escaping @MainActor (NSMenu) -> Void) {
        self.fill = fill
        super.init(title: "")
        delegate = self
    }

    @available(*, unavailable)
    required init(coder: NSCoder) {
        fatalError("menus are made in code")
    }

    func menuNeedsUpdate(_ menu: NSMenu) { fill(menu) }
}
