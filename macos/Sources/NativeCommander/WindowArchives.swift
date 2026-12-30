import AppKit
import SwiftUI

/// What the window does with archives: looking into them, taking files out, and making new ones.
extension MainWindowController {
    func addArchiveCommands() {
        let hasArchives: () -> Bool = { [weak self] in self?.chosenArchives.isEmpty == false }
        commands.add(
            "File",
            [
                nil,
                command("archive.create", "Compress…", "archivebox", "opt+f5") { $0.createArchive() }
                    .possible { [weak self] in self?.table.cursorID != nil },
                command("archive.extractHere", "Extract Here", "shippingbox", "opt+shift+f9") { window in
                    window.transfer(.unpack, window.chosenArchives, to: window.active.folder, ask: false)
                }.possible(hasArchives),
                command("archive.extract", "Extract to Other Pane", "", "opt+f9") { window in
                    window.transfer(
                        .unpack, window.chosenArchives, to: window.folderForCopies,
                        ask: window.store.settings.askBeforeCopy)
                }.possible(hasArchives),
                command("go.inside", "Open as Archive", "") { window in
                    guard let path = window.table.cursorPath else { return }
                    window.active.open(joined(window.active.folder, path))
                }.possible { [weak self] in
                    self?.cursorFile.map { !$0.isFolderLike && self?.table.isChoicePacked == false } ?? false
                },
                command("file.openOutside", "Open in Default App", "") { window in
                    guard let path = window.table.cursorPath else { return }
                    window.openFile(joined(window.active.folder, path))
                }.possible { [weak self] in self?.cursorFile?.isFolderLike == false },
            ])
    }

    /// Nothing can be changed in an archive. This comes after all commands are there.
    func protectArchives() {
        let isChosenPacked: () -> Bool = { [weak self] in self?.table.isChoicePacked == true }
        let isHerePacked: () -> Bool = { [weak self] in self?.active.archive.isEmpty == false }
        let isTherePacked: () -> Bool = { [weak self] in
            guard let self else { return false }
            return other !== active && !other.archive.isEmpty
        }
        let rules: [(ids: [String], isPacked: () -> Bool)] = [
            (
                [
                    "file.move", "file.rename", "file.trash", "file.delete", "edit.cut", "archive.create",
                ], isChosenPacked
            ),
            (["file.copyHere", "file.newFolder", "file.newFile", "edit.paste", "edit.moveHere"], isHerePacked),
            (["file.copy", "file.move", "file.newFolderInOther", "archive.extract"], isTherePacked),
        ]
        for rule in rules {
            for id in rule.ids { commands[id]?.forbid(rule.isPacked) }
        }
    }

    private var cursorFile: FileRow? { table.cursorID.flatMap { table.listing?.entry($0) } }

    /// Where a copy goes when nobody says anything else. With a single pane that shows an archive this is
    /// the folder in which the archive lies.
    var folderForCopies: String {
        let archive = other === active ? active.archive : ""
        return archive.isEmpty ? other.folder : parentOf(archive)
    }

    /// The selected files if all of them are archives by their names.
    var chosenArchives: [String] {
        // Of an archive in an archive nothing can be read before it is taken out.
        guard let listing = table.listing, !table.isChoicePacked else { return [] }
        let isArchive = { (id: UInt32) in
            listing.entry(id).map { !$0.isFolderLike && Archives.isName(nameOf($0.name)) } ?? false
        }
        let chosen = listing.chosen
        // Whoever has selected a hundred thousand files does not wait for each of them.
        return chosen.count <= 1000 && chosen.allSatisfy(isArchive) ? table.chosenPaths : []
    }

    private func createArchive() {
        let sources = table.chosenPaths
        guard !sources.isEmpty else { return }
        let hasOther = !isOnePane && other !== active && other.archive.isEmpty
        let model = PackModel(
            operations, store, sources, here: active.folder, there: hasOther ? other.folder : "")
        packSheet = model
        let sheet = present(PackSheet(model: model))
        model.onEnd = { [weak self, weak sheet] job, folder in
            guard let self else { return }
            packSheet = nil
            sheet?.end()
            active.takeKeys()
            guard job != 0 else { return }
            for pane in [active, other] where pane.folder == folder && packing[job] == nil {
                packing[job] = (pane, pane.table.cursorPath)
            }
            transferStarted()
        }
    }

    /// Shows where the new archive is, unless the person has gone on to something else meanwhile.
    func archiveMade(_ job: Operations.Job) {
        guard let (pane, cursor) = packing.removeValue(forKey: job.id), let made = job.created.first,
            pane.table.cursorPath == cursor
        else { return }
        pane.expectCursor(made)
    }

    // MARK: Passwords

    /// Asks for the password of an archive. `path` leads to it or into it.
    func askForPassword(
        _ path: String, skip: (@MainActor () -> Void)? = nil, cancelled: @escaping @MainActor () -> Void = {},
        _ unlocked: @escaping @MainActor () -> Void
    ) {
        Task { [weak self] in
            let archive = await Paths.inBackground { Archives.of(path) }
            guard let self else { return }
            let model = PasswordModel(archive: archive.isEmpty ? path : archive, canSkip: skip != nil)
            passwordSheet = model
            let sheet = present(PasswordSheet(model: model))
            model.onEnd = { [weak self, weak sheet] end in
                self?.passwordSheet = nil
                sheet?.end()
                if self?.window?.attachedSheet == nil { self?.active.takeKeys() }
                if end == .unlocked { self?.icons.thumbnails.tryAgain() }
                // The next question can only come when this window has gone.
                DispatchQueue.main.async {
                    switch end {
                    case .unlocked: unlocked()
                    case .skipped: skip?()
                    case .cancelled: cancelled()
                    }
                }
            }
        }
    }

    /// A job could not read everything, and now it tries once more.
    func unlock(_ job: Operations.JobID, _ path: String) {
        bar.isListOpen = false
        askForPassword(path) { [weak self] in self?.operations.retryFailed(job) }
    }

    /// Asks for it and then shows again what is shown of the archive.
    func unlock(_ path: String) {
        askForPassword(path) { [weak self] in self?.showAgain() }
    }

    func showAgain() {
        for pane in panes {
            if pane.table.listing == nil { pane.reread() } else { pane.table.refreshRows() }
        }
        forgetOutside()
        lookBeside()
    }

    // MARK: Files for other programs

    /// Calls `run` with files that other programs can read: the files themselves, or copies of those that
    /// are in an archive.
    func withFiles(_ paths: [String], _ run: @escaping @MainActor ([String]) -> Void) {
        let mayBePacked = { [archive = active.archive] (path: String) in
            Archives.contains(archive, path) || Archives.named(in: path) != nil
        }
        guard paths.contains(where: mayBePacked) else {
            run(paths)
            return
        }
        // Only the last wish counts.
        takingOut?.stop()
        let goOn = Archives.GoOn()
        takingOut = goOn
        Task { [weak self] in
            // What takes longer than this is mentioned.
            try? await Task.sleep(for: .milliseconds(400))
            if let self, takingOut === goOn { bar.say("Unpacking “\(nameOf(paths[0]))”…") }
        }
        Task { [weak self] in
            let taken = await Paths.inBackground { Result { try Self.files(for: paths, goOn) } }
            guard let self, takingOut === goOn else { return }
            takingOut = nil
            switch taken {
            case .success(let files):
                // The other program may need it longer than this window is open.
                if files != paths { Archives.leaveCopies() }
                run(files)
            case .failure(let error as Archives.Failure) where error.isLocked:
                askForPassword(paths[0]) { [weak self] in self?.withFiles(paths, run) }
            case .failure(let error as Archives.Failure) where error.isTooLarge:
                showProblem(
                    "This File Is Too Large to Open It from an Archive",
                    "Copy “\(nameOf(paths[0]))” out of the archive first.")
            case .failure(let error):
                showProblem(
                    "“\(nameOf(paths[0]))” Could Not Be Unpacked",
                    (error as? Archives.Failure)?.message ?? error.localizedDescription)
            }
        }
    }

    private nonisolated static func files(for paths: [String], _ goOn: Archives.GoOn) throws -> [String] {
        try paths.map { path in
            guard Archives.isInside(path) else { return path }
            return try Archives.takeOut(path, atMost: FilesOutside.largest, goOn)
        }
    }

    /// Says why another program did not get the files, because that one cannot know it.
    func outsideRefused(_ failure: Archives.Failure) {
        if failure.isLocked {
            bar.say("Another program can have this only after the password")
        } else if failure.isTooLarge {
            bar.say("Too large for another program. Copy it out of the archive first")
        } else {
            bar.say("Could not unpack it for the other program: \(failure.message)")
        }
    }
}
