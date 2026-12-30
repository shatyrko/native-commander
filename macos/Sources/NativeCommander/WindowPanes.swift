import AppKit
import SwiftUI

/// One to four panes: how they stand, which one has the keys, where files go from there, and Workspaces.
extension MainWindowController {
    var active: Pane { panes[activeIndex] }
    /// The pane into which files go; the active one itself if there is no other.
    var other: Pane { panes[destinationIndex] }
    var arrangement: Arrangement { panesView.arrangement }

    /// Where something goes that is to be opened in the other pane, seen from any of them.
    func neighbour(of pane: Pane) -> Pane? {
        pane === active ? (panes.count > 1 ? other : nil) : active
    }

    func activate(_ index: Int, takeKeys: Bool = true) {
        let index = min(max(0, index), panes.count - 1)
        makeTerminalLarge(false)
        if index != activeIndex { destinationIndex = activeIndex }
        activeIndex = index
        for (place, pane) in panes.enumerated() { pane.view.isActive = place == index }
        updateDestination()
        if isOnePane || isPreviewShown { place() }
        if takeKeys { active.takeKeys() }
        updateFolder()
        selectionChanged()
    }

    /// Puts the panes where the arrangement wants them.
    func place(_ arrangement: Arrangement? = nil) {
        let isCovered = isPreviewShown && !isOnePane && panes.count > 1
        panesView.show(
            panes.map(\.view), arrangement ?? self.arrangement, alone: isOnePane ? activeIndex : nil,
            cover: isCovered ? (previewView, destinationIndex) : nil)
        if !isCovered { moveEditorOut() }
    }

    /// The same panes in another order or with other sizes.
    func rearrange(_ change: (inout Arrangement) -> Void) {
        var new = arrangement
        change(&new)
        place(new)
        saveState()
    }

    func showOnePane(_ one: Bool) {
        isOnePane = one
        place()
        saveState()
    }

    func swapPanes() {
        panes.swapAt(activeIndex, destinationIndex)
        swap(&activeIndex, &destinationIndex)
        place()
        saveState()
    }

    // MARK: The destination

    func nextDestination() {
        guard panes.count > 2 else { return }
        let next = (destinationIndex + 1) % panes.count
        destinationIndex = next == activeIndex ? (next + 1) % panes.count : next
        updateDestination()
        if isPreviewShown { place() }
        saveState()
    }

    /// Makes sure that it is another pane, and says which one if there is more than one other.
    private func updateDestination() {
        destinationIndex = min(max(0, destinationIndex), panes.count - 1)
        if destinationIndex == activeIndex { destinationIndex = (activeIndex + 1) % panes.count }
        for pane in panes { pane.view.isDestination = panes.count > 2 && pane === other }
    }

    // MARK: How many there are

    func setPaneCount(_ count: Int) {
        while panes.count < count {
            let pane = Pane(icons: icons)
            panes.append(pane)
            connect(pane)
            use(store.settings, in: pane)
            pane.table.filter(filterText)
        }
        while panes.count > count { panes.removeLast().end() }
    }

    func addPane() {
        guard panes.count < Arrangement.most else { return }
        let folder = active.folder
        var new = arrangement
        new.addPane()
        isOnePane = false
        setPaneCount(new.count)
        panes[panes.count - 1].restore(.init(), folder: folder)
        place(new)
        activate(panes.count - 1)
        saveState()
    }

    func removePane(_ index: Int) {
        guard panes.count > 1, panes.indices.contains(index) else { return }
        var new = arrangement
        new.removePane(index)
        panes.remove(at: index).end()
        // The next one has the keys, or the last one if there is no next.
        if activeIndex > index { activeIndex -= 1 }
        activeIndex = min(activeIndex, panes.count - 1)
        if destinationIndex > index { destinationIndex -= 1 }
        place(new)
        activate(activeIndex)
        saveState()
    }

    // MARK: Whole views

    /// `allTabs`: with every tab of every pane, and not only with the folder that is shown.
    func view(allTabs: Bool = true) -> ViewState {
        var view = ViewState(arrangement)
        view.panes = panes.map { $0.state(allTabs: allTabs) }
        view.active = activeIndex
        view.destination = destinationIndex
        view.inStep = isInStep
        view.preview = isPreviewShown
        return view
    }

    func show(_ wanted: ViewState) {
        viewBefore = view()
        isOnePane = false
        setPaneCount(wanted.arrangement.count)
        for (index, pane) in panes.enumerated() {
            pane.restore(wanted.panes.indices.contains(index) ? wanted.panes[index] : .init(), folder: nil)
        }
        activeIndex = 0
        place(wanted.arrangement)
        activate(wanted.active)
        destinationIndex = wanted.destination
        updateDestination()
        isInStep = wanted.inStep
        isPreviewShown = wanted.preview && panes.count > 1
        place()
        lookBeside()
        saveState()
    }

    /// The other panes go the same way as the one in which a person moves, if they walk in step.
    func moved(_ leader: Pane, from: String, to: String) {
        guard isInStep, leader === active else { return }
        for pane in panes where pane !== leader { pane.follow(from: from, to: to) }
    }

    // MARK: Workspaces

    func updateWorkspace(_ index: Int) {
        guard store.settings.workspaces.indices.contains(index) else { return }
        store.settings.workspaces[index].view = view(allTabs: false)
        bar.show(.init(text: "Updated “\(store.settings.workspaces[index].name)”"))
    }

    func deleteWorkspace(_ index: Int) {
        guard store.settings.workspaces.indices.contains(index) else { return }
        let gone = store.settings.workspaces.remove(at: index)
        bar.show(
            .init(text: "Deleted “\(gone.name)”") { [weak self] in
                guard let self else { return }
                store.settings.workspaces.insert(gone, at: min(index, store.settings.workspaces.count))
            })
    }

    /// Keeps what is shown now under a name.
    func askForWorkspace() {
        ask(
            "Save This View", "It keeps how the panes stand and the folder of each pane.",
            text: Pane.title(of: active.folder), button: "Save"
        ) { [weak self] in self?.saveWorkspace($0) }
    }

    func saveWorkspace(_ name: String) {
        guard let name = freeWorkspaceName(name, except: nil) else { return }
        store.settings.workspaces.append(Workspace(name: name, view: view(allTabs: false)))
    }

    func renameWorkspace(_ index: Int) {
        guard store.settings.workspaces.indices.contains(index) else { return }
        ask(
            "Rename Workspace", "", text: store.settings.workspaces[index].name, button: "Rename"
        ) { [weak self] in
            guard let self, let name = freeWorkspaceName($0, except: index) else { return }
            store.settings.workspaces[index].name = name
        }
    }

    private func freeWorkspaceName(_ text: String, except index: Int?) -> String? {
        let name = text.trimmingCharacters(in: .whitespaces)
        guard !name.isEmpty else { return nil }
        let isTaken = store.settings.workspaces.enumerated().contains { $0 != index && $1.name == name }
        if isTaken { showProblem("The Name “\(name)” Is Already Taken", "Choose another one.") }
        return isTaken ? nil : name
    }

    /// The menu with all of them, in the menu bar.
    func fillWorkspaceMenu(_ menu: NSMenu) {
        menu.removeAllItems()
        for workspace in store.settings.workspaces {
            menu.addItem(ActionItem(workspace.name) { [weak self] in self?.show(workspace.view) })
        }
        if menu.items.isEmpty {
            menu.addItem(withTitle: "No Workspaces", action: nil, keyEquivalent: "")
        }
    }

    // MARK: The pictures of the layouts

    func showLayouts() {
        guard let window else { return }
        if let popover = layouts, popover.isShown {
            popover.close()
            return
        }
        let popover = NSPopover()
        popover.animates = Self.popoversMove
        layouts = popover
        let run: (LayoutsView.Choice) -> Void = { [weak self, weak popover] choice in
            popover?.close()
            self?.choose(choice)
        }
        let view = LayoutsView(
            now: arrangement, workspaces: store.settings.workspaces,
            canAdd: panes.count < Arrangement.most, canRemove: panes.count > 1,
            canGoBack: viewBefore != nil, choose: run)
        let controller = NSHostingController(rootView: view)
        controller.sizingOptions = [.preferredContentSize]
        popover.contentViewController = controller
        popover.behavior = .transient
        if let item = window.toolbar?.items.first(where: { $0.itemIdentifier.rawValue == "view.layouts" }),
            window.toolbar?.isVisible == true
        {
            popover.show(relativeTo: item)
        } else {
            let room = panesView.safeAreaRect
            popover.show(
                relativeTo: NSRect(x: room.midX, y: room.minY, width: 1, height: 1), of: panesView,
                preferredEdge: .maxY)
        }
    }

    func choose(_ choice: LayoutsView.Choice) {
        switch choice {
        case .arrangement(let arrangement): show(ViewState(arrangement))
        case .add: commands.run("pane.add")
        case .remove: commands.run("pane.remove")
        case .turn: commands.run("pane.turn")
        case .even: commands.run("pane.equal")
        case .back: commands.run("layout.back")
        case .save: commands.run("workspace.save")
        case .open(let index):
            if store.settings.workspaces.indices.contains(index) {
                show(store.settings.workspaces[index].view)
            }
        case .update(let index): updateWorkspace(index)
        case .rename(let index): renameWorkspace(index)
        case .delete(let index): deleteWorkspace(index)
        }
    }

    // MARK: Commands

    func addPaneCommands() {
        let several: () -> Bool = { [weak self] in self?.panes.count ?? 1 > 1 }
        var list: [Command?] = [
            command("pane.next", "Next Pane", "arrow.right.square", "tab") {
                $0.activate(($0.activeIndex + 1) % $0.panes.count)
            }.possible(several),
            command("pane.previous", "Previous Pane", "arrow.left.square", "shift+tab") {
                $0.activate(($0.activeIndex + $0.panes.count - 1) % $0.panes.count)
            }.possible(several),
        ]
        for index in 0..<Arrangement.most {
            let number = index + 1
            list.append(
                command(
                    "pane.\(number)", "Pane \(number)", "",
                    "ctrl+\(number)" + (index < 2 ? " opt+f\(number)" : "")
                ) { $0.activate(index) }
                .possible { [weak self] in self.map { index < $0.panes.count } ?? false })
        }
        list += [
            nil,
            command("pane.swap", "Swap Panes", "arrow.triangle.swap", "ctrl+cmd+u") { $0.swapPanes() }
                .possible(several),
            command("pane.destination", "Next Destination", "square.and.arrow.down", "ctrl+cmd+r") {
                $0.nextDestination()
            }.possible { [weak self] in self?.panes.count ?? 1 > 2 },
            command("pane.inStep", "Walk in Step", "link", "ctrl+cmd+y") {
                $0.isInStep.toggle()
                $0.saveState()
            }.possible(several).on { [weak self] in self?.isInStep == true },
            nil,
            command("pane.add", "Add Pane", "plus.rectangle", "ctrl+cmd+n") { $0.addPane() }
                .possible { [weak self] in self?.panes.count ?? 1 < Arrangement.most },
            command("pane.remove", "Remove Pane", "minus.rectangle", "ctrl+cmd+w") {
                $0.removePane($0.activeIndex)
            }.possible(several),
            command("view.onePane", "One Pane", "rectangle", "shift+cmd+1") {
                $0.showOnePane(!$0.isOnePane)
            }.possible(several).on { [weak self] in self?.isOnePane == true },
            command("pane.turn", "Turn Layout", "rotate.right", "ctrl+cmd+h") { window in
                window.rearrange { $0.turn() }
            }.possible(several),
            command("pane.equal", "Equal Sizes", "rectangle.split.2x1") { window in
                window.rearrange { $0.evenAll() }
            }.possible(several),
            nil,
            command("view.layouts", "Layouts and Workspaces…", "rectangle.split.3x1", "opt+cmd+0") {
                $0.showLayouts()
            },
        ]
        func layout(_ id: String, _ title: String, _ key: String, _ arrangement: Arrangement) {
            list.append(
                command(id, title, "", key) { $0.show(ViewState(arrangement)) }
                    .on { [weak self] in self?.arrangement.looksLike(arrangement) == true })
        }
        layout("layout.two", "Two Panes", "opt+cmd+2", .beside(2))
        layout("layout.three", "Three Panes", "opt+cmd+3", .beside(3))
        layout("layout.four", "Four Panes", "opt+cmd+4", Arrangement.ready(4)[1])
        layout("layout.twoStacked", "Two Panes, Stacked", "opt+cmd+5", .stacked(2))
        layout("layout.threeStacked", "Three Panes, Stacked", "opt+cmd+6", .stacked(3))
        list += [
            command("layout.back", "Back to Previous View", "arrow.uturn.backward", "ctrl+cmd+delete") {
                if let before = $0.viewBefore { $0.show(before) }
            }.possible { [weak self] in self?.viewBefore != nil },
            nil,
            command("workspace.save", "Save This View…", "square.and.arrow.down.on.square") {
                $0.askForWorkspace()
            },
        ]
        commands.add("Panes", list)
    }

    /// The colors for the ground of a pane, to be put into a menu.
    func tintMenu(of pane: Pane) -> NSMenuItem {
        let menu = NSMenu()
        for (name, color) in [("None", nil)] + PaneView.tints.map({ ($0.name, Optional($0.color)) }) {
            let tint = color == nil ? "" : name
            let item = ActionItem(name) { [weak self, weak pane] in
                pane?.view.tint = tint
                self?.saveState()
            }
            item.state = pane.view.tint == tint ? .on : .off
            if let color { item.image = Self.dot(color) }
            menu.addItem(item)
        }
        let item = NSMenuItem(title: "Color of Pane", action: nil, keyEquivalent: "")
        item.submenu = menu
        return item
    }

    static func dot(_ color: NSColor) -> NSImage {
        NSImage(size: NSSize(width: 12, height: 12), flipped: false) { place in
            color.setFill()
            NSBezierPath(ovalIn: place.insetBy(dx: 1, dy: 1)).fill()
            return true
        }
    }
}
