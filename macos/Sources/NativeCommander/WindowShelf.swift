import AppKit

/// The Drop Zone: files that are taken along from folder to folder, beside the panes.
extension MainWindowController {
    func addShelfCommands() {
        let any = { [weak self] in self?.shelf.count ?? 0 > 0 }
        commands.add(
            "Drop Zone",
            [
                command("view.shelf", "Show Drop Zone", "tray", "ctrl+cmd+z") {
                    $0.showShelf(!$0.isShelfShown)
                }.titled { [weak self] in
                    self?.isShelfShown == true ? "Hide Drop Zone" : "Show Drop Zone"
                },
                command("shelf.focus", "Move the Keys to the Drop Zone", "", "opt+cmd+z") { window in
                    window.showShelf(true)
                    window.shelfPanel.files.takeKeys()
                },
                nil,
                command("shelf.add", "Add to Drop Zone", "tray.and.arrow.down", "ctrl+cmd+a") {
                    $0.addToShelf()
                }.possible { [weak self] in self?.table.listing?.marks.count ?? 0 > 0 },
                nil,
                command("shelf.copyHere", "Copy Everything to This Folder", "doc.on.doc") {
                    $0.fromShelf(.copy, $0.shelf.paths)
                }.possible(any),
                command("shelf.moveHere", "Move Everything to This Folder", "arrow.right.doc.on.clipboard") {
                    $0.fromShelf(.move, $0.shelf.paths)
                }.possible(any),
                nil,
                command("shelf.clear", "Empty the Drop Zone", "xmark") { window in
                    window.takeOff(window.shelf.paths)
                }.possible(any),
            ])
    }

    func makeShelf() -> NSSplitViewItem {
        let holder = NSViewController()
        holder.view = shelfPanel
        let item = NSSplitViewItem(viewController: holder)
        item.minimumThickness = 200
        item.maximumThickness = 460
        item.canCollapse = true
        item.isCollapsed = true
        // The panes get what the window gains and lose what it loses.
        item.holdingPriority = .init(261)
        shelfWatch = item.observe(\.isCollapsed) { [weak self] _, _ in
            Task { @MainActor in self?.shelfMoved() }
        }
        return item
    }

    func connectShelf() {
        shelf.onChange = { [weak self] in
            guard let self else { return }
            shelfPanel.update()
            shelfPeek.update()
            shelfButton?.show(count: shelf.count)
        }
        shelf.onLook = { [weak self] in
            self?.shelfPanel.files.refreshRows()
            self?.shelfPeek.files.refreshRows()
        }
        shelfPanel.onHide = { [weak self] in self?.showShelf(false) }
        shelfPanel.onNewSection = { [weak self] in self?.askForSection() }
        shelfPanel.onMenu = { [weak self] in self?.shelfMenu() }
        shelfPanel.onWhereTo = { [weak self] in self?.whereToMenu(moving: $0) }
        shelfPanel.files.onKeys = { [weak self] taken in
            self?.panes.forEach { $0.view.areKeysElsewhere = taken }
        }
        shelfPeek.isUseful = { [weak self] in self?.isShelfShown == false }
        for files in [shelfPanel.files, shelfPeek.files] { connect(files) }

        panesView.addSubview(shelfEdge)
        shelfEdge.room = { [weak self] in self?.panesView.area ?? .zero }
        shelfEdge.isUseful = { [weak self] in
            self?.isShelfShown == false && self?.store.settings.shelfAtEdge == true
        }
        shelfEdge.onDrop = { [weak self] in self?.putOnShelf($0) }
        Drops.onHover = { [weak self] in self?.shelfEdge.hover($0) }
        shelf.look()
    }

    private func connect(_ files: ShelfView) {
        files.onOpen = { [weak self] in self?.openFromShelf($0) }
        files.onLook = { [weak self, weak files] in self?.toggleQuickLook(of: files) }
        files.onSelection = { [weak self, weak files] in
            if let self, let files, files === previewedShelf { reloadQuickLook() }
        }
        files.onKeysReturned = { [weak self] in
            self?.shelfPeek.close()
            self?.window?.makeKeyAndOrderFront(nil)
            self?.active.takeKeys()
        }
        files.onRemove = { [weak self] in self?.takeOff($0) }
        files.onClipboard = { [weak self] paths, cut in
            Clipboard.put(paths, cut: cut)
            self?.updateCut()
        }
        files.onTransfer = { [weak self, weak files] moving in
            if let files { self?.fromShelf(moving ? .move : .copy, files.chosenOrAll) }
        }
        files.onMenu = { [weak self, weak files] in files.flatMap { self?.shelfItemMenu($0) } }
        files.onSectionMenu = { [weak self] in self?.sectionMenu($0) }
    }

    var isShelfShown: Bool { shelfItem.isCollapsed == false }

    func showShelf(_ shown: Bool) {
        guard shown != isShelfShown else { return }
        if !shown, shelfPanel.files.hasKeys { active.takeKeys() }
        shelfPeek.close()
        shelf.look()
        if isStarted, window?.isVisible == true {
            shelfItem.animator().isCollapsed = !shown
        } else {
            shelfItem.isCollapsed = !shown
        }
    }

    /// Its edge can be dragged away too.
    private func shelfMoved() {
        if !isShelfShown, shelfPanel.files.hasKeys { active.takeKeys() }
        saveState()
    }

    var shelfButton: ShelfButton? {
        window?.toolbar?.items.first { $0.itemIdentifier.rawValue == "view.shelf" }?.view as? ShelfButton
    }

    func makeShelfButton() -> NSToolbarItem {
        let item = NSToolbarItem(itemIdentifier: .init("view.shelf"))
        let button = ShelfButton()
        button.show(count: shelf.count)
        button.target = self
        button.action = #selector(shelfClicked(_:))
        button.onHover = { [weak self, weak button] in self?.shelfPeek.pointer(isHere: $0, on: button) }
        button.onDrag = { [weak self, weak button] in
            if let button { self?.shelfPeek.dragged(over: button) }
        }
        button.onDrop = { [weak self] in self?.putOnShelf($0) }
        item.view = button
        item.label = "Drop Zone"
        let key = commands["view.shelf"]?.keys.first.map { " (\($0.symbols))" } ?? ""
        item.toolTip = "Drop Zone" + key
        return item
    }

    @objc func shelfClicked(_ sender: Any?) {
        shelfPeek.close()
        showShelf(!isShelfShown)
    }

    // MARK: Putting in and taking out

    func addToShelf() {
        if table.isChoicePacked {
            bar.say("Files in an archive have to be copied out first")
        } else {
            putOnShelf(table.chosenPaths)
        }
    }

    func putOnShelf(_ paths: [String]) {
        guard !paths.isEmpty else { return }
        let section = shelf.latest
        let count = shelf.put(paths)
        if count < Set(paths).count {
            bar.say("The Drop Zone is full: it holds \(Shelf.mostItems) items")
            return
        }
        guard !isShelfShown, !shelfPeek.isOpen, store.settings.showDone else { return }
        let name = shelf.sections[section].name
        let place = name.isEmpty ? "the Drop Zone" : "“\(name)”"
        bar.show(
            .init(
                text: count == 1 ? "“\(nameOf(paths[0]))” is in \(place)" : "\(Texts.items(count)) are in \(place)",
                symbol: "tray.full.fill", button: "Show", undo: { [weak self] in self?.showShelf(true) }))
    }

    /// The files themselves stay where they are.
    func takeOff(_ paths: [String]) {
        guard !paths.isEmpty else { return }
        shelf.remove(paths)
        saidThatOff(paths.count)
    }

    private func saidThatOff(_ count: Int) {
        guard count > 0 else { return }
        bar.show(
            .init(
                text: count == 1
                    ? "Taken off the Drop Zone. The file is where it was."
                    : "\(Texts.items(count)) taken off the Drop Zone. The files are where they were.",
                button: "Bring Back", undo: { [weak self] in self?.shelf.takeBack() }))
    }

    func openFromShelf(_ path: String) {
        shelfPeek.close()
        Task { [weak self] in
            let isFolder = await Paths.isFolder(path)
            guard let self else { return }
            // A program is a folder, but nobody wants to see what is in it.
            if isFolder, !NSWorkspace.shared.isFilePackage(atPath: path) {
                active.open(path)
                active.takeKeys()
            } else {
                openFile(path)
            }
        }
    }

    func fromShelf(_ kind: Operations.Transfer, _ paths: [String]) {
        guard active.archive.isEmpty else {
            bar.say("Files inside an archive cannot be changed")
            return
        }
        transfer(kind, paths, to: active.folder, ask: store.settings.askBeforeCopy)
    }

    // MARK: Menus

    /// All folders that are open in the panes, the ones that can be seen first.
    var openFolders: [String] {
        let seen = isOnePane ? [active.folder] : [active.folder] + panes.map(\.folder)
        var folders: [String] = []
        for folder in seen + panes.flatMap({ $0.tabs.map(\.folder) })
        where !folders.contains(folder) && !Archives.isFull(folder) { folders.append(folder) }
        return folders
    }

    func whereToMenu(moving: Bool) -> NSMenu {
        let menu = NSMenu()
        let paths = shelfPanel.files.chosenOrAll
        guard !paths.isEmpty else { return menu }
        let what = paths.count == 1 ? "“\(nameOf(paths[0]))”" : Texts.items(paths.count)
        menu.addItem(.sectionHeader(title: "\(moving ? "Move" : "Copy") \(what) to"))
        for folder in openFolders {
            let entry = item(Pane.title(of: folder), "folder") { [weak self] in
                self?.dropped(paths, on: folder, moving: moving)
            }
            entry.toolTip = shortPath(folder)
            if #available(macOS 14.4, *), folder != "/" { entry.subtitle = shortPath(parentOf(folder)) }
            menu.addItem(entry)
        }
        return menu
    }

    func shelfItemMenu(_ files: ShelfView) -> NSMenu {
        let paths = files.chosen
        guard let path = paths.first else { return shelfMenu() }
        let menu = NSMenu()
        if paths.count == 1 {
            menu.addItem(item("Open", "arrow.up.forward.app") { [weak self] in self?.openFromShelf(path) })
            menu.addItem(item("Quick Look", "eye") { [weak files] in files?.onLook() })
            menu.addItem(
                item("Show in Its Folder", "folder") { [weak self] in
                    self?.shelfPeek.close()
                    self?.active.reveal(path)
                    self?.active.takeKeys()
                })
            menu.addItem(.separator())
        }
        let here = Pane.title(of: active.folder)
        menu.addItem(item("Copy to “\(here)”", "doc.on.doc") { [weak self] in self?.fromShelf(.copy, paths) })
        menu.addItem(
            item("Move to “\(here)”", "arrow.right.doc.on.clipboard") { [weak self] in self?.fromShelf(.move, paths) })
        menu.addItem(
            item("Copy as Pathname", "link") { Clipboard.put(text: paths.joined(separator: "\n")) })
        let share = NSSharingServicePicker(items: paths.map { URL(fileURLWithPath: $0) })
        menu.addItem(share.standardShareMenuItem)
        menu.addItem(.separator())
        if shelf.sections.count > 1 {
            let others = NSMenu()
            for section in shelf.sections.indices {
                others.addItem(
                    item(shelf.name(of: section)) { [weak self] in
                        self?.shelf.put(paths, at: Shelf.Spot(section: section))
                    })
            }
            let entry = NSMenuItem(title: "Move to Section", action: nil, keyEquivalent: "")
            entry.submenu = others
            menu.addItem(entry)
        }
        menu.addItem(item("Take off the Drop Zone", "xmark") { [weak self] in self?.takeOff(paths) })
        return menu
    }

    func sectionMenu(_ section: Int) -> NSMenu {
        let menu = NSMenu()
        guard shelf.sections.indices.contains(section) else { return menu }
        menu.addItem(item("Rename…", "pencil") { [weak self] in self?.askForSection(section) })
        let paths = shelf.sections[section].paths
        if !paths.isEmpty {
            menu.addItem(item("Empty Section", "xmark") { [weak self] in self?.takeOff(paths) })
        }
        menu.addItem(
            item("Remove Section", "minus.circle") { [weak self] in
                self?.shelf.remove(section: section)
                self?.saidThatOff(paths.count)
            })
        return menu
    }

    func shelfMenu() -> NSMenu {
        let menu = NSMenu()
        if shelf.sections.count < Shelf.mostSections {
            menu.addItem(item("New Section…", "plus") { [weak self] in self?.askForSection() })
        }
        let missing = shelf.missing
        if !missing.isEmpty {
            menu.addItem(
                item("Take off What Was Not Found", "exclamationmark.triangle") { [weak self] in
                    self?.takeOff(missing)
                })
        }
        for id in ["shelf.copyHere", "shelf.moveHere", "", "shelf.clear", "view.shelf"] {
            menu.addItem(commands[id].map { CommandItem($0, in: commands) } ?? .separator())
        }
        return menu
    }

    /// The name of a new section, or another name for an old one.
    func askForSection(_ section: Int? = nil) {
        ask(
            section == nil ? "New Section" : "Rename Section",
            "Sections keep files for different things apart.",
            text: section.map { shelf.sections[$0].name } ?? "", button: section == nil ? "Create" : "Rename"
        ) { [weak self] text in
            let name = text.trimmingCharacters(in: .whitespacesAndNewlines)
            guard !name.isEmpty else { return }
            if let section { self?.shelf.rename(section: section, to: name) } else { self?.shelf.addSection(name) }
        }
    }
}
