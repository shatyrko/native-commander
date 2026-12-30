import AppKit
import CNativeCommander

/// The terminal below the panes: when it is there, and what goes back and forth between it and the lists.
extension MainWindowController {
    func addTerminalCommands() {
        commands.add(
            "Terminal",
            [
                command("terminal.toggle", "Show Terminal", "terminal", "ctrl+`") { window in
                    if window.isTerminalShown, window.terminal.hasKeys {
                        window.showTerminal(false)
                    } else {
                        window.showTerminal(true)
                        window.terminal.takeKeys()
                    }
                }.titled { [weak self] in
                    self?.isTerminalShown == true && self?.terminal.hasKeys == true
                        ? "Hide Terminal" : "Show Terminal"
                },
                command("terminal.switch", "Switch Between Files and Terminal", "arrow.up.arrow.down", "ctrl+cmd+j") {
                    window in
                    if window.isTerminalShown, window.terminal.hasKeys {
                        window.makeTerminalLarge(false)
                        window.active.takeKeys()
                    } else {
                        window.showTerminal(true)
                        window.terminal.takeKeys()
                    }
                },
                command("terminal.new", "New Terminal", "plus") { window in
                    window.showTerminal(true, begin: false)
                    window.terminal.openTab(window.folderForTerminal)
                    window.terminal.takeKeys()
                },
                command("terminal.large", "Large Terminal", "arrow.up.left.and.arrow.down.right", "ctrl+cmd+m") {
                    window in
                    let large = !(window.isTerminalShown && window.panesView.isBelowLarge)
                    window.showTerminal(true)
                    window.makeTerminalLarge(large)
                    window.terminal.takeKeys()
                }.on { [weak self] in self?.isTerminalShown == true && self?.panesView.isBelowLarge == true },
                nil,
                command("terminal.goHere", "Go to This Folder in the Terminal", "arrow.down.right", "ctrl+cmd+g") {
                    $0.goInTerminal()
                },
                command("terminal.showFolder", "Show the Terminal’s Folder in the Pane", "folder", "ctrl+cmd+e") {
                    window in
                    guard let folder = window.terminal.current?.state().folder, !folder.isEmpty else { return }
                    window.makeTerminalLarge(false)
                    window.active.open(folder)
                    window.active.takeKeys()
                }.possible { [weak self] in self?.isTerminalShown == true && self?.terminal.current != nil },
                command("terminal.insertPath", "Insert Path into the Terminal", "link", "opt+cmd+return") { window in
                    let paths = window.table.chosenPaths
                    window.showTerminal(true)
                    if window.terminal.current?.insertPaths(paths.isEmpty ? [window.active.folder] : paths) == false {
                        window.bar.say("A name contains characters that a terminal cannot take")
                    }
                    window.terminal.takeKeys()
                }.possible { [weak self] in self?.table.isChoicePacked == false },
            ])
    }

    func connectTerminal() {
        terminal.onNew = { [weak self] in self?.commands.run("terminal.new") }
        terminal.onHide = { [weak self] in self?.showTerminal(false) }
        terminal.onEmpty = { [weak self] in self?.showTerminal(false) }
        terminal.onKeys = { [weak self] taken in self?.panes.forEach { $0.view.areKeysElsewhere = taken } }
        terminal.onFile = { [weak self] in self?.openFile($0) }
        terminal.onLink = { [weak self] in self?.follow($0) }
        terminal.onQuestion = { [weak self] title, detail, button, done in
            self?.confirm(title, detail, button: button, isDangerous: true, done)
        }
        panesView.onHeight = { [weak self] in self?.saveState() }
    }

    var isTerminalShown: Bool { panesView.isBelowShown }

    /// An archive is no folder for a shell, but it lies in one.
    private var folderForTerminal: String {
        active.archive.isEmpty ? active.folder : parentOf(active.archive)
    }

    /// `begin`: starts a shell if there is none yet.
    func showTerminal(_ shown: Bool, begin: Bool = true) {
        if shown != isTerminalShown {
            let hadKeys = terminal.hasKeys
            if !shown { makeTerminalLarge(false) }
            panesView.showBelow(shown, isMoving: isStarted && window?.isVisible == true)
            if !shown, hadKeys { active.takeKeys() }
            saveState()
        }
        if shown, begin, terminal.tabCount == 0 { terminal.openTab(folderForTerminal) }
    }

    func makeTerminalLarge(_ large: Bool) {
        guard panesView.isBelowLarge != large else { return }
        // A pane that is hidden may not keep the keys.
        if large { terminal.takeKeys() }
        panesView.isBelowLarge = large
        terminal.isLarge = large
    }

    private func goInTerminal() {
        let folder = folderForTerminal
        guard terminal.tabCount > 0 else {
            showTerminal(true)
            return
        }
        showTerminal(true)
        guard let view = terminal.current, view.state().folder != folder else { return }
        switch view.goTo(folder) {
        case NC_WENT_NOT_NAME: bar.say("The name contains characters that a terminal cannot take")
        case NC_WENT_NOT_BUSY:
            bar.show(
                .init(
                    text: "“\(view.state().program)” is running in the terminal", symbol: "info.circle",
                    button: "New Terminal", undo: { [weak self] in self?.commands.run("terminal.new") }))
        default: break
        }
    }

    private func follow(_ link: TerminalView.Link) {
        guard link.isThere else { return }
        guard link.isFile else {
            if let url = URL(string: link.target) {
                openAddress(url)
            } else {
                showProblem("No App Can Open This Address", link.target)
            }
            return
        }
        makeTerminalLarge(false)
        Task { [weak self] in
            let isFolder = await Paths.isFolder(link.target)
            guard let self else { return }
            if isFolder { active.open(link.target) } else { active.reveal(link.target) }
            active.takeKeys()
        }
    }
}
