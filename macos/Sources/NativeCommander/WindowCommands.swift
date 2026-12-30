import AppKit
import UniformTypeIdentifiers

/// Every command with its place in the menu bar and its keys, and the menus of the right mouse button.
extension MainWindowController {
    func addCommands() {
        commands.isBlocked = { [weak self] in
            guard let window = self?.window else { return true }
            let key = NSApplication.shared.keyWindow
            return window.attachedSheet != nil || key is SideWindow
        }
        commands.add(
            Self.appName,
            [
                Command("app.settings", "Settings…", symbol: "gearshape", keys: "cmd+,") { [weak self] in
                    self?.showSettings(.general)
                },
                Command("app.palette", "All Commands…", symbol: "command", keys: "shift+cmd+p") {
                    [weak self] in self?.showPalette()
                },
                Command("app.keys", "Keyboard Shortcuts…", symbol: "keyboard", keys: "f1") { [weak self] in
                    self?.showSettings(.keys)
                },
            ])
        addFileCommands()
        addEditCommands()
        addSelectCommands()
        addLookCommands()
        addViewCommands()
        addPaneCommands()
        addGoCommands()
        addTerminalCommands()
        addShelfCommands()
        protectArchives()
    }

    private var hasCursor: () -> Bool {
        { [weak self] in self?.table.cursorID != nil }
    }
    private var hasChosen: () -> Bool {
        { [weak self] in self?.table.listing?.marks.count ?? 0 > 0 }
    }
    /// The Finder knows nothing of what is in an archive.
    private var hasChosenOnDisk: () -> Bool {
        { [weak self] in self?.table.listing?.marks.count ?? 0 > 0 && self?.table.isChoicePacked == false }
    }

    func command(
        _ id: String, _ title: String, _ symbol: String = "", _ keys: String = "",
        _ action: @escaping (MainWindowController) -> Void
    ) -> Command {
        Command(id, title, symbol: symbol, keys: keys) { [weak self] in
            if let self { action(self) }
        }
    }

    private func addFileCommands() {
        commands.add(
            "File",
            [
                command("tab.new", "New Tab", "plus.square.on.square", "cmd+t") {
                    $0.active.newTab($0.active.folder)
                },
                command("file.newFolder", "New Folder…", "folder.badge.plus", "f7 shift+cmd+n") {
                    $0.askForNewFolder(in: $0.active)
                },
                command("file.newFolderInOther", "New Folder in Other Pane…", "", "shift+f7") {
                    $0.askForNewFolder(in: $0.other)
                },
                command("file.newFile", "New File…", "doc.badge.plus", "shift+f4 opt+cmd+n") {
                    $0.askForNewFile()
                },
                nil,
                command("go.open", "Open", "arrow.up.forward.app", "cmd+o return enter cmd+down") {
                    $0.active.activateCursor()
                }.possible(hasCursor),
                command("tab.newFromFolder", "Open in New Tab", "", "cmd+return") { window in
                    window.active.newTab(window.cursorFolder ?? window.active.folder)
                },
                command("file.view", "Quick Look", "eye", "cmd+y space f3") { $0.toggleQuickLook() }
                    .possible(hasCursor),
                command("file.edit", "Open in Editor", "pencil", "f4") { $0.editCursor() }
                    .possible { [weak self] in
                        guard let table = self?.table, let id = table.cursorID else { return false }
                        return table.listing?.entry(id)?.isFolderLike == false
                    },
                command("file.editHere", "Edit Text", "square.and.pencil", "shift+f3") {
                    $0.editText($0.textAtCursor)
                }.possible { [weak self] in self?.textAtCursor != nil },
                nil,
                command("file.copy", "Copy to Other Pane", "doc.on.doc", "f5") {
                    $0.transferToOther(.copy)
                }.possible(hasChosen),
                command(
                    "file.move", "Move to Other Pane", "arrow.right.doc.on.clipboard", "f6"
                ) { $0.transferToOther(.move) }.possible(hasChosen),
                command("file.copyHere", "Duplicate…", "plus.square.on.square", "cmd+d shift+f5") {
                    $0.transfer(.copy, $0.table.chosenPaths, to: $0.active.folder, ask: true)
                }.possible(hasChosen),
                command("file.rename", "Rename", "character.cursor.ibeam", "f2 shift+f6") {
                    $0.active.takeKeys()
                    $0.table.startRename()
                }.possible(hasCursor),
                nil,
                command("file.info", "Get Info", "info.circle", "cmd+i") { $0.showInfo() }
                    .possible(hasChosenOnDisk),
                command("file.permissions", "Permissions…", "lock") {
                    $0.askForPermissions($0.table.chosenPaths)
                }.possible(hasChosenOnDisk),
                command("file.compare", "Compare Folders…", "arrow.left.arrow.right.square", "shift+cmd+f2") {
                    $0.compareFolders()
                }.possible { [weak self] in self?.panes.count ?? 0 > 1 },
                command("file.checksums", "Checksums…", "checkmark.seal") { $0.showChecksums($0.chosenFiles) }
                    .possible { [weak self] in self?.hasChosenFiles == true },
                command("file.sizes", "Calculate Folder Sizes", "sum", "shift+cmd+s") {
                    $0.active.countSizes()
                }.possible { [weak self] in self?.active.canCountSizes == true },
                command("file.reveal", "Show in Finder", "", "") { window in
                    NSWorkspace.shared.activateFileViewerSelecting(
                        window.table.chosenPaths.map { URL(fileURLWithPath: $0) })
                }.possible(hasChosenOnDisk),
            ])
        addArchiveCommands()
        addDocumentCommands()
        commands.add(
            "File",
            [
                nil,
                command("file.trash", "Move to Trash", "trash", "cmd+delete f8 forwarddelete") {
                    $0.trash($0.table.chosenPaths)
                }.possible(hasChosen),
                command(
                    "file.delete", "Delete Permanently…", "trash.slash",
                    "opt+cmd+delete shift+f8 shift+forwarddelete"
                ) { $0.askToRemove($0.table.chosenPaths) }.possible(hasChosen),
                nil,
                command("tab.reopen", "Reopen Closed Tab", "", "shift+cmd+t") { $0.active.reopenTab() }
                    .possible { [weak self] in self?.active.canReopenTab == true },
                command("tab.close", "Close Tab", "xmark", "cmd+w") { window in
                    if window.active.tabs.count > 1 {
                        window.active.closeTab()
                    } else {
                        window.window?.performClose(nil)
                    }
                }.titled { [weak self] in
                    self?.active.tabs.count ?? 1 > 1 ? "Close Tab" : "Close Window"
                },
            ])
    }

    private func addEditCommands() {
        let text = { (paths: [String]) in Clipboard.put(text: paths.joined(separator: "\n")) }
        commands.add(
            "Edit",
            [
                command("edit.undo", "Undo", "arrow.uturn.backward", "cmd+z") { $0.operations.undo() }
                    .possible { [weak self] in self?.operations.undoLabel != nil }
                    .titled { [weak self] in
                        self?.operations.undoLabel.map { "Undo \(Texts.name(of: $0))" } ?? "Undo"
                    }
                    .through(#selector(FileTableView.undo(_:))),
                command("edit.redo", "Redo", "arrow.uturn.forward", "shift+cmd+z") {
                    $0.operations.redo()
                }
                .possible { [weak self] in self?.operations.redoLabel != nil }
                .titled { [weak self] in
                    self?.operations.redoLabel.map { "Redo \(Texts.name(of: $0))" } ?? "Redo"
                }
                .through(#selector(FileTableView.redo(_:))),
                command("edit.history", "History…", "clock.arrow.circlepath", "ctrl+opt+cmd+z") { $0.showHistory() },
                nil,
                command("edit.cut", "Cut", "scissors", "cmd+x") { $0.putOnClipboard(cut: true) }
                    .possible(hasChosen).through(#selector(NSText.cut(_:))),
                command("edit.copy", "Copy", "doc.on.doc", "cmd+c") { $0.putOnClipboard(cut: false) }
                    .possible(hasChosen).through(#selector(NSText.copy(_:))),
                command("edit.paste", "Paste", "clipboard", "cmd+v") { $0.paste(moving: false) }
                    .possible { Clipboard.hasFiles || Clipboard.hasContents }
                    .through(#selector(NSText.paste(_:))),
                command("edit.moveHere", "Move Copied Items Here", "", "opt+cmd+v") {
                    $0.paste(moving: true)
                }.possible { Clipboard.hasFiles },
                nil,
                command("edit.copyPath", "Copy as Pathname", "link", "opt+cmd+c") { window in
                    let paths = window.table.chosenPaths
                    text(paths.isEmpty ? [window.active.folder] : paths)
                },
                command("edit.copyName", "Copy Name", "textformat", "ctrl+cmd+c") {
                    text($0.table.chosenPaths.map(nameOf))
                }.possible(hasChosen),
                command("edit.copyContents", "Copy Text of the File", "text.viewfinder") {
                    $0.copyTextOf($0.chosenFiles)
                }.possible { [weak self] in self?.hasChosenFiles == true },
                command("edit.copyFolderPath", "Copy Path of Folder", "folder") {
                    text([$0.active.folder])
                },
            ])
    }

    private func addSelectCommands() {
        func all(_ how: Listing.MarkAll) -> (MainWindowController) -> Void {
            { $0.table.changeMarks { $0.markAll(how) } }
        }
        func sameExtension(_ marked: Bool) -> (MainWindowController) -> Void {
            { window in
                guard let id = window.table.cursorID else { return }
                if marked {
                    window.table.addMarks { $0.markSameExtension(as: id, marked: true) }
                } else {
                    window.table.changeMarks { $0.markSameExtension(as: id, marked: false) }
                }
            }
        }
        commands.add(
            "Select",
            [
                command("mark.all", "Select All", "checkmark.circle", "cmd+a", all(.all))
                    .through(#selector(NSResponder.selectAll(_:))),
                command("mark.none", "Deselect All", "xmark.circle", "opt+cmd+a", all(.none)),
                command(
                    "mark.opposite", "Invert Selection", "arrow.left.arrow.right", "shift+cmd+i",
                    all(.opposite)),
                command("mark.again", "Restore Last Selection", "", "shift+cmd+a", all(.again)),
                nil,
                command("mark.pattern", "Select by Pattern…", "plus.circle", "opt+cmd+s") {
                    $0.askForPattern(marked: true)
                },
                command("mark.unpattern", "Deselect by Pattern…", "minus.circle", "opt+cmd+u") {
                    $0.askForPattern(marked: false)
                },
                command("mark.extension", "Select Same Extension", "", "opt+cmd+e", sameExtension(true))
                    .possible(hasCursor),
                command("mark.unextension", "Deselect Same Extension", "", "", sameExtension(false))
                    .possible(hasCursor),
                nil,
                command(
                    "mark.differences", "Select Differences Between Panes",
                    "rectangle.split.2x1", "shift+f2"
                ) { window in
                    guard let one = window.active.table.listing, let two = window.other.table.listing,
                        window.active.folder != window.other.folder
                    else { return }
                    _ = Listing.markDifferences(one, two)
                    // Tells both lists that their marks have changed.
                    window.panes.forEach { $0.table.changeMarks { _ in } }
                },
            ])
    }

    private func addViewCommands() {
        func sort(_ column: Column) -> (MainWindowController) -> Void {
            { window in
                let again = window.table.sortColumn == column
                window.table.sort(by: column, ascending: !(again && window.table.isAscending))
            }
        }
        func sorted(_ column: Column) -> () -> Bool {
            { [weak self] in self?.table.sortColumn == column }
        }
        /// Pictures grow in the grid, and otherwise the text does.
        func zoom(_ tile: @escaping (CGFloat) -> CGFloat, _ change: @escaping (Double) -> Double)
            -> (MainWindowController) -> Void
        {
            { window in
                if window.table.mode == .icons {
                    window.table.setTile(tile(window.table.tile))
                    return
                }
                let size = change(window.store.settings.textSize)
                window.store.settings.textSize = min(
                    max(size, Settings.textSizes.lowerBound), Settings.textSizes.upperBound)
            }
        }
        commands.add(
            "View",
            [
                command("sort.name", "Sort by Name", "", "ctrl+cmd+1", sort(.name)).on(sorted(.name)),
                command("sort.kind", "Sort by Kind", "", "ctrl+cmd+2", sort(.kind)).on(sorted(.kind)),
                command("sort.modified", "Sort by Date Modified", "", "ctrl+cmd+3", sort(.modified))
                    .on(sorted(.modified)),
                command("sort.size", "Sort by Size", "", "ctrl+cmd+4", sort(.size)).on(sorted(.size)),
                nil,
                command("view.filter", "Filter by Name", "line.3.horizontal.decrease", "cmd+f opt+f7") {
                    $0.filterItem.beginSearchInteraction()
                },
                command("view.hidden", "Show Hidden Files", "eye.slash", "shift+cmd+.") {
                    $0.store.settings.hiddenShown.toggle()
                }.on { [weak self] in self?.store.settings.hiddenShown == true },
                nil,
                command("view.places", "Show Sidebar", "sidebar.left", "ctrl+cmd+s") {
                    $0.splitController.toggleSidebar(nil)
                }.titled { [weak self] in
                    self?.splitController.splitViewItems.first?.isCollapsed == true
                        ? "Show Sidebar" : "Hide Sidebar"
                },
                command("view.jobs", "Show Jobs", "list.bullet", "cmd+j") { $0.showJobs() },
                nil,
                command("view.larger", "Larger", "plus.magnifyingglass", "cmd++ cmd+= shift+cmd+=", zoom({ $0 * 1.25 }, { $0 + 1 })),
                command("view.smaller", "Smaller", "minus.magnifyingglass", "cmd+-", zoom({ $0 / 1.25 }, { $0 - 1 })),
                command("view.usualSize", "Actual Size", "1.magnifyingglass", "cmd+0", zoom({ _ in 96 }, { _ in 13 })),
            ])
    }

    private func addGoCommands() {
        func open(_ folder: String) -> (MainWindowController) -> Void { { $0.active.open(folder) } }
        let home = NSHomeDirectory()
        commands.add(
            "Go",
            [
                command("go.back", "Back", "chevron.left", "cmd+[ opt+left") { $0.active.goBack() }
                    .possible { [weak self] in self?.active.canGoBack == true },
                command("go.forward", "Forward", "chevron.right", "cmd+] opt+right") {
                    $0.active.goForward()
                }.possible { [weak self] in self?.active.canGoForward == true },
                command("go.up", "Enclosing Folder", "arrow.up", "cmd+up delete") { $0.active.goUp() }
                    .possible { [weak self] in self?.active.canGoUp == true },
                nil,
                command("go.home", "Home", "house", "shift+cmd+h", open(home)),
                command("go.desktop", "Desktop", "menubar.dock.rectangle", "", open(joined(home, "Desktop"))),
                command("go.documents", "Documents", "doc", "", open(joined(home, "Documents"))),
                command("go.downloads", "Downloads", "arrow.down.circle", "opt+cmd+l", open(joined(home, "Downloads"))),
                command("go.applications", "Applications", "square.grid.3x3", "", open("/Applications")),
                command("go.root", "Computer", "internaldrive", "", open("/")),
                nil,
                command("go.folder", "Go to Folder…", "arrow.forward.folder", "shift+cmd+g cmd+p") {
                    $0.showGoTo()
                },
                command("go.search", "Search Files…", "magnifyingglass", "shift+cmd+f") { window in
                    // Whoever has filtered this folder now looks for the same thing below it.
                    let wanted = window.filterText
                    window.filterText = ""
                    window.active.startSearch(contents: false, name: wanted)
                },
                command("go.searchText", "Search Text in Files…", "text.magnifyingglass", "opt+cmd+f") {
                    $0.active.startSearch(contents: true)
                },
                command("go.reveal", "Show in Its Folder", "arrow.turn.left.up", "shift+cmd+o") { window in
                    if let path = window.table.cursorPath {
                        window.active.reveal(joined(window.active.folder, path))
                    }
                }.possible { [weak self] in
                    self?.active.showsFound == true && self?.table.cursorPath != nil
                },
                command("go.path", "Edit Path", "pencil", "cmd+l") { $0.active.view.path.startEditing() },
                command("go.places", "Go to Sidebar", "sidebar.left", "ctrl+cmd+b") { window in
                    window.splitController.splitViewItems.first?.isCollapsed = false
                    window.sidebar.takeKeys()
                },
                command("go.refresh", "Refresh", "arrow.clockwise", "cmd+r") { $0.active.reread() },
                command("go.server", "Connect to Server…", "network", "cmd+k") { $0.askForServer() },
                command("go.eject", "Eject Disk", "eject", "cmd+e") { window in
                    if let disk = window.sidebar.diskToEject(near: window.active.folder) {
                        window.eject(disk.name, disk.path)
                    }
                }.possible { [weak self] in
                    self.map { $0.sidebar.diskToEject(near: $0.active.folder) != nil } ?? false
                },
                nil,
                command("go.inOther", "Open in Other Pane", "rectangle.split.2x1", "opt+cmd+o") { window in
                    window.other.open(window.cursorFolder ?? window.active.folder)
                },
                nil,
                command("tab.next", "Next Tab", "", "ctrl+tab shift+cmd+]") { $0.active.nextTab(1) }
                    .possible { [weak self] in self?.active.tabs.count ?? 1 > 1 },
                command("tab.previous", "Previous Tab", "", "ctrl+shift+tab shift+cmd+[") {
                    $0.active.nextTab(-1)
                }.possible { [weak self] in self?.active.tabs.count ?? 1 > 1 },
            ])
    }

    /// The folder under the cursor, if it is one.
    var cursorFolder: String? {
        guard let id = table.cursorID, let listing = table.listing,
            listing.entry(id)?.isFolderLike == true
        else { return nil }
        return joined(active.folder, listing.path(of: id))
    }

    // MARK: Menus of the right mouse button

    private func add(_ ids: [String?], to menu: NSMenu) {
        for id in ids {
            if let command = id.flatMap({ commands[$0] }) {
                if !command.isForbidden() { menu.addItem(CommandItem(command, in: commands)) }
            } else if id == nil, menu.items.last?.isSeparatorItem == false {
                menu.addItem(.separator())
            }
        }
    }

    func item(_ title: String, _ symbol: String = "", _ run: @escaping @MainActor () -> Void) -> NSMenuItem {
        let item = ActionItem(title, run)
        if #available(macOS 26, *), !symbol.isEmpty {
            item.image = NSImage(systemSymbolName: symbol, accessibilityDescription: nil)
        }
        return item
    }

    func entryMenu(onEntry: Bool) -> NSMenu {
        let menu = HoldingMenu()
        menu.table = table
        guard onEntry else {
            add(["file.newFolder", "file.newFile", nil, "edit.paste", "edit.moveHere", nil], to: menu)
            add(["mark.all", "mark.opposite", "mark.pattern", nil], to: menu)
            add(["tab.new", "go.refresh", "edit.copyFolderPath"], to: menu)
            return menu
        }
        let (paths, isPacked) = (table.chosenPaths, table.isChoicePacked)
        let name = table.cursorID.flatMap { table.listing?.entry($0) }.map { nameOf($0.name) } ?? ""
        add(["go.open"], to: menu)
        if paths.count == 1, cursorFolder == nil, !isPacked {
            // An archive can be opened in two ways.
            let isArchive = Archives.isName(name)
            if Archives.mayBeArchive(name) || (isArchive && !store.settings.archivesOpened) {
                add(["go.inside"], to: menu)
            } else if isArchive {
                add(["file.openOutside"], to: menu)
            }
        }
        if let first = paths.first {
            let with = NSMenuItem(title: "Open With", action: nil, keyEquivalent: "")
            with.submenu = openWithMenu(paths, first)
            if !isPacked || cursorFolder == nil { menu.addItem(with) }
            if paths.count == 1, !isPacked, NSWorkspace.shared.isFilePackage(atPath: first) {
                menu.addItem(item("Show Package Contents") { [weak self] in self?.active.open(first) })
            }
        }
        if cursorFolder != nil, paths.count == 1 { add(["tab.newFromFolder", "go.inOther"], to: menu) }
        add([nil, "file.copy", "file.move", "file.copyHere", "file.rename", nil], to: menu)
        if !chosenArchives.isEmpty { add(["archive.extractHere", "archive.extract"], to: menu) }
        add(["archive.create", nil, "file.view"], to: menu)
        if paths.count == 1, textAtCursor != nil { add(["file.editHere"], to: menu) }
        if !isPacked {
            if cursorFolder != nil || paths.count > 1 { add(["file.sizes"], to: menu) }
            add(["file.info", "file.permissions"], to: menu)
            let share = NSSharingServicePicker(items: paths.map { URL(fileURLWithPath: $0) })
            menu.addItem(share.standardShareMenuItem)
        }
        if hasChosenFiles { add(["file.checksums"], to: menu) }
        // They are only for some files, and nobody should have to read about them for the others.
        let ofDocuments = [
            "file.pdfPages", "file.pdfShrink", "file.convertPictures", "file.toMarkdown", "edit.copyContents", "file.toObsidian",
        ]
        add(ofDocuments.filter { commands[$0]?.isPossible() == true }, to: menu)
        add([nil, "edit.copy", "edit.cut", "edit.paste", "edit.copyPath", "edit.copyName", nil], to: menu)
        if !isPacked {
            let tags = NSMenuItem(title: "Tags", action: nil, keyEquivalent: "")
            tags.submenu = tagsMenu(paths)
            menu.addItem(tags)
        }
        add(["mark.extension", nil, "file.trash"], to: menu)
        return menu
    }

    private func openWithMenu(_ paths: [String], _ first: String) -> NSMenu {
        let menu = NSMenu()
        let (space, url) = (NSWorkspace.shared, URL(fileURLWithPath: first))
        var usual = space.urlForApplication(toOpen: url)
        var apps = space.urlsForApplications(toOpen: url)
        if table.isChoicePacked, let type = UTType(filenameExtension: url.pathExtension) {
            // There is no such file for the system yet, so it can only go by the kind.
            (usual, apps) = (space.urlForApplication(toOpen: type), space.urlsForApplications(toOpen: type))
        }
        if let usual { apps = [usual] + apps.filter { $0 != usual } }
        for (index, app) in apps.enumerated() {
            let name = FileManager.default.displayName(atPath: Paths.of(app))
            let isUsual = index == 0 && usual != nil
            let item = ActionItem(isUsual ? "\(name) (default)" : name) { [weak self] in
                self?.open(paths, with: app)
            }
            let icon = NSWorkspace.shared.icon(forFile: Paths.of(app))
            icon.size = NSSize(width: 16, height: 16)
            item.image = icon
            menu.addItem(item)
            if isUsual, apps.count > 1 { menu.addItem(.separator()) }
        }
        if !apps.isEmpty { menu.addItem(.separator()) }
        menu.addItem(ActionItem("Other…") { [weak self] in self?.chooseApp(for: paths) })
        return menu
    }

    private func tagsMenu(_ paths: [String]) -> NSMenu {
        let menu = NSMenu()
        let tags = paths.map(Tags.names)
        for tag in Tags.usual {
            let isOn = !tags.isEmpty && tags.allSatisfy { $0.contains(tag.name) }
            let item = ActionItem(tag.name) { [weak self] in self?.setTag(tag.name, !isOn, of: paths) }
            item.state = isOn ? .on : .off
            if let color = Tags.color(tag.number) { item.image = Self.dot(color) }
            menu.addItem(item)
        }
        return menu
    }

    func pathMenu(_ path: String, in pane: Pane) -> NSMenu {
        let menu = NSMenu()
        menu.addItem(item("Copy as Pathname", "link") { Clipboard.put(text: path) })
        menu.addItem(item("Copy Name", "textformat") { Clipboard.put(text: nameOf(path)) })
        menu.addItem(.separator())
        menu.addItem(item("Open in New Tab", "plus.square.on.square") { pane.newTab(path) })
        menu.addItem(
            item("Open in Other Pane", "rectangle.split.2x1") { [weak self] in
                self?.neighbour(of: pane)?.open(path)
            })
        menu.addItem(item("Add to Sidebar", "star") { [weak self] in self?.sidebar.addFavorite(path) })
        menu.addItem(.separator())
        menu.addItem(item("Edit Path", "pencil") { pane.view.path.startEditing() })
        menu.addItem(tintMenu(of: pane))
        return menu
    }

    func tabMenu(_ index: Int, in pane: Pane) -> NSMenu {
        let menu = NSMenu()
        let folder = pane.tabs[index].folder
        let there = neighbour(of: pane)
        menu.addItem(item("Duplicate Tab") { pane.newTab(folder) })
        menu.addItem(item("Open in Other Pane") { there?.newTab(folder) })
        let move = item("Move to Other Pane") {
            there?.newTab(folder)
            pane.closeTab(index)
        }
        let close = item("Close Tab") { pane.closeTab(index) }
        let others = item("Close Other Tabs") { pane.closeOtherTabs(index) }
        for one in [move, close, others] where pane.tabs.count > 1 { menu.addItem(one) }
        menu.addItem(.separator())
        menu.addItem(item("Copy as Pathname") { Clipboard.put(text: folder) })
        menu.addItem(tintMenu(of: pane))
        return menu
    }

    func placeMenu(_ entry: Sidebar.Entry) -> NSMenu {
        if let server = entry.server { return serverMenu(entry, server) }
        let menu = NSMenu()
        let path = entry.path
        menu.addItem(item("Open") { [weak self] in self?.active.open(path) })
        menu.addItem(item("Open in New Tab") { [weak self] in self?.active.newTab(path) })
        menu.addItem(item("Open in Other Pane") { [weak self] in self?.other.open(path) })
        menu.addItem(item("Copy as Pathname") { Clipboard.put(text: path) })
        menu.addItem(.separator())
        if let index = entry.favorite {
            menu.addItem(item("Rename in Sidebar…") { [weak self] in self?.renameFavorite(index) })
            menu.addItem(
                item("Remove from Sidebar") { [weak self] in
                    self?.store.settings.favorites.remove(at: index)
                })
        } else {
            menu.addItem(item("Add to Favorites") { [weak self] in self?.sidebar.addFavorite(path) })
        }
        if entry.isEjectable {
            menu.addItem(item("Eject “\(entry.title)”", "eject") { [weak self] in self?.sidebar.eject(entry) })
        }
        return menu
    }

    // MARK: Lists to choose from

    func showSettings(_ page: SettingsWindow.Page) {
        let window = settingsWindow ?? SettingsWindow(store: store, commands: commands)
        settingsWindow = window
        window.open(page)
    }

    func showPalette() {
        let known = commands.all.filter { $0.id != "app.palette" && commands.isPossible($0) }
        show(
            Palette(placeholder: "Type a Command") { [weak self] text in
                let scored = known.compactMap { command -> (Int, Command)? in
                    let title = Palette.score(text, command.title)
                    let group = Palette.score(text, "\(command.group) \(command.title)") - 200
                    let score = max(title, group)
                    return score > 0 ? (score, command) : nil
                }
                let sorted = text.isEmpty ? scored : scored.sorted { $0.0 > $1.0 }
                return sorted.map { _, command in
                    Palette.Item(
                        title: command.titleNow?() ?? command.title, detail: command.group,
                        key: command.keys.first?.symbols ?? "",
                        symbol: command.symbol.isEmpty ? "command" : command.symbol,
                        run: { self?.commands.run(command) })
                }
            })
    }

    func showGoTo() {
        show(
            Palette(placeholder: "A Few Letters of a Folder, or a Path") { [weak self] text in
                self?.foldersFor(text) ?? []
            })
    }

    private func show(_ palette: Palette) {
        self.palette = palette
        if let window { palette.open(over: window) }
    }

    private func foldersFor(_ text: String) -> [Palette.Item] {
        var known: Set<String> = []
        var items: [Palette.Item] = []
        func add(_ folder: String, _ symbol: String) {
            guard known.insert(folder).inserted else { return }
            items.append(
                Palette.Item(
                    title: Pane.title(of: folder),
                    detail: folder == "/" ? "/" : shortPath(parentOf(folder)), key: "", symbol: symbol,
                    run: { [weak self] in self?.active.open(folder) }))
        }
        if ["/", "~", "."].contains(where: text.hasPrefix) {
            add(typedPath(text, from: active.folder), "arrow.forward")
        }
        for folder in visits.search(text, most: 40) where folder != active.folder { add(folder, "clock") }
        for entry in sidebar.entries where Palette.score(text, entry.title) > 0 {
            add(entry.path, entry.symbol)
        }
        return items
    }
}

/// A menu item with its action in it.
@MainActor
final class ActionItem: NSMenuItem {
    private let run: @MainActor () -> Void

    init(_ title: String, _ run: @escaping @MainActor () -> Void) {
        self.run = run
        super.init(title: title, action: #selector(chosen(_:)), keyEquivalent: "")
        target = self
    }

    @available(*, unavailable)
    required init(coder: NSCoder) {
        fatalError("menus are made in code")
    }

    @objc private func chosen(_ sender: Any?) { run() }
}

/// While this menu is open, nobody replaces the rows that it is about.
@MainActor
private final class HoldingMenu: NSMenu, NSMenuDelegate {
    weak var table: FileTable?

    init() {
        super.init(title: "")
        delegate = self
    }

    @available(*, unavailable)
    required init(coder: NSCoder) {
        fatalError("menus are made in code")
    }

    func menuWillOpen(_ menu: NSMenu) { table?.holdStill(true) }
    func menuDidClose(_ menu: NSMenu) { table?.holdStill(false) }
}
