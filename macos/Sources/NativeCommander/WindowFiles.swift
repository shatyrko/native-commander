import AppKit
import QuickLookUI
import SwiftUI
import UniformTypeIdentifiers

/// What the window does with files: opening, copying, moving, names, the trash, the clipboard, the jobs.
extension MainWindowController {
    // MARK: Opening

    func openFile(_ path: String) {
        withFiles([path]) { [weak self] files in
            self?.openOutside(files[0])
            if files != [path] { self?.sayThatItIsACopy() }
        }
    }

    private func sayThatItIsACopy() {
        bar.say("This is a copy. Changes do not go back into the archive")
    }

    private func openOutside(_ path: String) {
        NSWorkspace.shared.open(
            URL(fileURLWithPath: path), configuration: NSWorkspace.OpenConfiguration()
        ) { _, error in
            guard let message = error?.localizedDescription else { return }
            Task { @MainActor [weak self] in
                self?.showProblem("“\(nameOf(path))” Could Not Be Opened", message)
            }
        }
    }

    func open(_ paths: [String], with app: URL) {
        withFiles(paths) { [weak self] files in
            self?.open(files.map { URL(fileURLWithPath: $0) }, inside: app)
            if files != paths { self?.sayThatItIsACopy() }
        }
    }

    private func open(_ urls: [URL], inside app: URL) {
        NSWorkspace.shared.open(
            urls, withApplicationAt: app, configuration: NSWorkspace.OpenConfiguration()
        ) { _, error in
            guard let message = error?.localizedDescription else { return }
            Task { @MainActor [weak self] in self?.showProblem("The File Could Not Be Opened", message) }
        }
    }

    func chooseApp(for paths: [String]) {
        guard let window else { return }
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.application]
        panel.directoryURL = URL(fileURLWithPath: "/Applications")
        panel.prompt = "Open"
        panel.beginSheetModal(for: window) { [weak self] answer in
            if answer == .OK, let app = panel.url { self?.open(paths, with: app) }
        }
    }

    /// In the editor from the settings, or in the program that macOS uses for the file.
    func editCursor() {
        guard let cursor = table.cursorPath else { return }
        let path = joined(active.folder, cursor)
        if store.settings.editor.isEmpty {
            openFile(path)
        } else {
            open([path], with: URL(fileURLWithPath: store.settings.editor))
        }
    }

    /// The window of the Finder with everything about a file.
    func showInfo() {
        let board = NSPasteboard(name: .init("native-commander.info"))
        board.clearContents()
        board.setPropertyList(table.chosenPaths, forType: .init("NSFilenamesPboardType"))
        if !NSPerformService("Finder/Show Info", board) { NSSound.beep() }
    }

    func setTag(_ name: String, _ isOn: Bool, of paths: [String]) {
        for path in paths {
            var names = Tags.names(of: path).filter { $0 != name }
            if isOn { names.append(name) }
            do {
                try Tags.set(names, of: path)
            } catch {
                showProblem("The Tag Could Not Be Changed", error.localizedDescription)
                break
            }
        }
        icons.forget(in: active.folder)
        table.refreshRows()
    }

    // MARK: Copying and moving

    func transferToOther(_ kind: Operations.Transfer) {
        transfer(kind, table.chosenPaths, to: folderForCopies, ask: store.settings.askBeforeCopy)
    }

    /// `ask`: show the plan first. Without it a window opens only if something has to be decided.
    func transfer(_ kind: Operations.Transfer, _ sources: [String], to folder: String, ask: Bool) {
        guard !sources.isEmpty else { return }
        // An archive is mostly unpacked beside itself, and that is no copy under the same name.
        let isSameFolder = kind != .unpack && sources.allSatisfy { parentOf($0) == folder }
        // Nobody sees where files go in these cases, so the plan is always shown.
        let isUnseen = folder != active.folder && (isOnePane || other === active)
        let isShown = ask || isSameFolder || isUnseen
        let model = CopyModel(
            operations, kind, sources, to: folder, store.settings, makesDestination: isShown)
        if isShown {
            show(model)
        } else {
            startQuietly(model)
        }
    }

    /// A window opens only if something has to be decided.
    func startQuietly(_ model: CopyModel) {
        quiet.append(model)
        let (kind, sources) = (model.kind, model.sources)
        model.onEnd = { [weak self, weak model] job in
            self?.quiet.removeAll { $0 === model }
            if job != 0 { self?.transferStarted(kind, sources) }
        }
        model.onLocked = { [weak self, weak model] in self?.unlock($0, for: model) }
        model.go()
        lookAtQuiet()
    }

    /// Plans that turn out to need a person get their window.
    private func lookAtQuiet() {
        for model in quiet {
            model.look()
            let isStuck = !model.isPossible || model.needsAnswers || model.plan?.fits == false
            guard isStuck, !model.isCounting, quiet.contains(where: { $0 === model }),
                window?.attachedSheet == nil
            else { continue }
            quiet.removeAll { $0 === model }
            show(model)
        }
    }

    private func show(_ model: CopyModel) {
        sheet = model
        model.show()
        let isAsking = Binding { [store] in
            store.settings.askBeforeCopy
        } set: { [store] in
            store.settings.askBeforeCopy = $0
        }
        let window = present(CopySheet(model: model, isAsking: isAsking))
        let command =
            switch model.kind {
            case .copy: "file.copy"
            case .move: "file.move"
            case .unpack: "archive.extract"
            }
        window.yesKeys = commands[command]?.keys ?? []
        window.onYes = { [weak model] in model?.go() }
        model.onLocked = { [weak self, weak model] in self?.unlock($0, for: model) }
        let (kind, sources) = (model.kind, model.sources)
        model.onEnd = { [weak self, weak window, weak model] job in
            self?.sheet = nil
            if let window { self?.window?.endSheet(window) }
            self?.active.takeKeys()
            guard job != 0 else { return }
            if let model, model.isLeavingOut, !model.leftOut.isEmpty {
                self?.store.settings.leaveOut = model.leftOut
            }
            self?.transferStarted(kind, sources)
        }
    }

    /// A copy wanted to start, but this archive needs a password.
    private func unlock(_ archive: String, for model: CopyModel?) {
        // A window with the plan stays open when nobody knows the password.
        let isQuiet = quiet.contains { $0 === model }
        askForPassword(
            archive, skip: { [weak model] in model?.skipLocked() },
            cancelled: { [weak model] in if isQuiet { model?.cancel() } }
        ) { [weak model] in model?.unlocked() }
    }

    /// Shows a view as a sheet of this window, or of the sheet that is open already.
    @discardableResult
    func present(_ view: some View) -> SheetWindow {
        let controller = NSHostingController(rootView: view)
        controller.sizingOptions = [.preferredContentSize]
        let sheet = SheetWindow(contentViewController: controller)
        sheet.styleMask = [.titled]
        var host = window
        while let next = host?.attachedSheet { host = next }
        host?.beginSheet(sheet)
        return sheet
    }

    /// The person goes on with other files meanwhile, so the selection goes down to one file.
    func transferStarted(_ kind: Operations.Transfer = .copy, _ sources: [String] = []) {
        if kind == .move { shelf.leave(sources) }
        guard let cursor = table.cursorPath, table.listing?.marks.count ?? 0 > 1 else { return }
        table.setCursor(cursor)
    }

    func dropped(_ paths: [String], on folder: String, moving: Bool) {
        guard !paths.isEmpty else { return }
        let model = CopyModel(
            operations, moving ? .move : .copy, paths, to: folder, store.settings, makesDestination: false)
        startQuietly(model)
    }

    func putOnClipboard(cut: Bool) {
        let paths = table.chosenPaths
        guard !paths.isEmpty else { return }
        let packed: Set<String>
        if let listing = table.listing, table.isChoicePacked {
            packed = Set(
                listing.chosen.filter(listing.isPacked).map { joined(table.folder, listing.path(of: $0)) })
        } else {
            packed = []
        }
        Clipboard.put(paths, packed: packed, cut: cut)
        updateCut()
    }

    /// Files that were cut are pale until they are pasted or something else is copied.
    func updateCut() {
        let cut = Clipboard.isCut ? Set(Clipboard.paths) : []
        panes.forEach { $0.table.setCut(cut) }
    }

    func paste(moving: Bool) {
        let paths = Clipboard.paths
        let folder = active.folder
        guard !paths.isEmpty else {
            if !moving { pasteContents(into: folder) }
            return
        }
        let moves = (moving || Clipboard.isCut) && !Clipboard.hasPacked
        if moves {
            // They are used up, and pasting them once more would only fail.
            Clipboard.clear()
            updateCut()
            if paths.allSatisfy({ parentOf($0) == folder }) { return }
        }
        dropped(paths, on: folder, moving: moves)
    }

    /// A text or a picture becomes a file.
    private func pasteContents(into folder: String) {
        guard let contents = Clipboard.contents() else {
            return bar.say("There is nothing on the clipboard that could be a file")
        }
        guard !contents.isSecret else {
            return bar.say("The clipboard holds a password, which does not belong into a file")
        }
        let write = { [weak self] (data: Data?) in
            guard let self else { return }
            guard let data else { return bar.say("The picture on the clipboard cannot be read") }
            if let problem = operations.writeFile(in: folder, contents.name, data) {
                showProblem("The File Could Not Be Created", problem)
            }
        }
        guard contents.needsPNG else { return write(contents.data) }
        // A photo takes a moment.
        let picture = contents.data
        Task { write(await Task.detached { Clipboard.png(of: picture) }.value) }
    }

    // MARK: Names and new things

    func rename(_ path: String, to name: String, in pane: Pane) {
        if let problem = operations.rename(path, to: name) {
            showProblem("“\(nameOf(path))” Could Not Be Renamed", problem)
            return
        }
        // The entry goes elsewhere in the order, and the cursor with it.
        if pane.table.rename == nil { pane.expectCursor(joined(parentOf(path), name)) }
    }

    func askForNewFolder(in pane: Pane) {
        let folder = pane.folder
        ask(
            "New Folder", "In “\(Pane.title(of: folder))”. Type a/b/c to make folders inside of each other.",
            text: "", button: "Create"
        ) { [weak self] text in
            let name = text.split(separator: "/", omittingEmptySubsequences: true).joined(separator: "/")
            guard let self, !name.isEmpty else { return }
            if let problem = operations.makeFolder(in: folder, name) {
                showProblem("The Folder Could Not Be Created", problem)
            } else {
                let first = name.split(separator: "/").first.map(String.init) ?? name
                pane.expectCursor(joined(folder, first))
            }
        }
    }

    func askForNewFile() {
        let (pane, folder) = (active, active.folder)
        ask("New File", "In “\(Pane.title(of: folder))”.", text: "", button: "Create") { [weak self] name in
            guard let self, !name.isEmpty else { return }
            if let problem = operations.makeFile(in: folder, name) {
                showProblem("The File Could Not Be Created", problem)
            } else {
                pane.expectCursor(joined(folder, name))
            }
        }
    }

    func askForPattern(marked: Bool) {
        ask(
            marked ? "Select by Pattern" : "Deselect by Pattern",
            "*.jpg; *.png fits both. *.jpg | draft* leaves the drafts out. Folders are not selected.",
            text: "*", button: marked ? "Select" : "Deselect"
        ) { [weak self] pattern in
            self?.mark(pattern: pattern, marked: marked)
        }
    }

    func mark(pattern: String, marked: Bool) {
        if marked {
            table.addMarks { $0.markPattern(pattern, marked: true) }
        } else {
            table.changeMarks { $0.markPattern(pattern, marked: false) }
        }
    }

    func renameFavorite(_ index: Int) {
        guard store.settings.favorites.indices.contains(index) else { return }
        let favorite = store.settings.favorites[index]
        let name = favorite.name.isEmpty ? Pane.title(of: favorite.path) : favorite.name
        ask("Rename in Sidebar", "The folder itself keeps its name.", text: name, button: "Rename") {
            [weak self] name in
            guard let self, store.settings.favorites.indices.contains(index) else { return }
            store.settings.favorites[index].name = name.trimmingCharacters(in: .whitespaces)
        }
    }

    // MARK: Questions

    /// Asks for one line of text.
    func ask(
        _ title: String, _ detail: String, text: String, button: String,
        _ done: @escaping @MainActor (String) -> Void
    ) {
        guard let window else { return }
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = detail
        alert.addButton(withTitle: button)
        alert.addButton(withTitle: "Cancel")
        let field = NSTextField(string: text)
        field.frame = NSRect(x: 0, y: 0, width: 300, height: 24)
        field.setAccessibilityLabel(title)
        alert.accessoryView = field
        alert.window.initialFirstResponder = field
        alert.beginSheetModal(for: window) { [weak self] answer in
            let text = field.stringValue
            self?.active.takeKeys()
            // The next question can only come when this window has gone.
            if answer == .alertFirstButtonReturn { DispatchQueue.main.async { done(text) } }
        }
    }

    func confirm(
        _ title: String, _ detail: String, button: String, isDangerous: Bool = false,
        suppress: (() -> Void)? = nil, _ done: @escaping @MainActor () -> Void
    ) {
        guard let window else { return }
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = detail
        alert.alertStyle = isDangerous ? .critical : .warning
        let yes = alert.addButton(withTitle: button)
        yes.hasDestructiveAction = isDangerous
        alert.addButton(withTitle: "Cancel")
        alert.showsSuppressionButton = suppress != nil
        alert.beginSheetModal(for: window) { answer in
            guard answer == .alertFirstButtonReturn else { return }
            if alert.suppressionButton?.state == .on { suppress?() }
            DispatchQueue.main.async { done() }
        }
    }

    func showProblem(_ title: String, _ detail: String) {
        guard let window else { return }
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = detail
        // A sheet may be open that stays.
        var host = window
        while let next = host.attachedSheet { host = next }
        alert.beginSheetModal(for: host)
    }

    private func names(_ paths: [String]) -> String {
        paths.count == 1 ? "“\(nameOf(paths[0]))”" : Texts.items(paths.count)
    }

    // MARK: Throwing away

    func trash(_ paths: [String]) {
        guard !paths.isEmpty else { return }
        guard store.settings.askBeforeTrash else {
            operations.trash(paths)
            return
        }
        confirm(
            "Move \(names(paths)) to the Trash?", "Undo brings it back.", button: "Move to Trash",
            suppress: { [weak self] in self?.store.settings.askBeforeTrash = false }
        ) { [weak self] in self?.operations.trash(paths) }
    }

    func askToRemove(_ paths: [String]) {
        guard !paths.isEmpty else { return }
        bar.isListOpen = false
        confirm(
            "Delete \(names(paths)) Permanently?", "This cannot be undone.", button: "Delete",
            isDangerous: true
        ) { [weak self] in self?.operations.remove(paths) }
    }

    // MARK: Jobs

    func showJobs() {
        panesView.isBarShown = true
        bar.isListOpen.toggle()
        if !bar.isListOpen { updateBar() }
    }

    func updateBar() {
        panesView.isBarShown = bar.isUseful || bar.isListOpen
    }

    func answerQuestions(of job: Operations.JobID) {
        bar.isListOpen = false
        var sheet: SheetWindow?
        sheet = present(
            QuestionsSheet(operations: operations, job: job) { [weak self] in
                if let sheet { self?.window?.endSheet(sheet) }
                sheet = nil
                self?.active.takeKeys()
            })
    }

    func reveal(_ job: Operations.Job) {
        bar.isListOpen = false
        guard let first = job.created.first else { return }
        active.reveal(first)
    }

    /// Up to 20 times a second while something is going on.
    func operationsChanged() {
        updateExpected()
        updateBar()
        sheet?.look()
        (sheetModel as? ComparisonModel)?.lookAtPlans()
        lookAtQuiet()
    }

    /// Shows the files that are on their way in the lists.
    func updateExpected() {
        for pane in panes { pane.table.setExpected(operations.expected(in: pane.folder)) }
    }

    func jobFinished(_ job: Operations.Job) {
        let isFailed = job.state == .doneWithFailures
        if isFailed { markFailed(job.failedSources) }
        let renamed = operations.renames.removeValue(forKey: job.id)
        for pane in panes {
            if let renamed, !isFailed { pane.renamed(renamed.from, renamed.to) }
            pane.lookAgain()
        }
        if let renamed, !isFailed { shelf.renamed(renamed.from, renamed.to) }
        shelf.look()
        if job.kind == .pack { archiveMade(job) }
        if job.kind == .mode || job.kind == .undo || job.kind == .redo { lookBeside() }
        let first = job.failures.first
        switch job.kind {
        case .writeFile where !isFailed:
            guard let file = job.created.first else { return }
            if active.folder == parentOf(file) { active.expectCursor(file) }
            let key = commands["file.rename"]?.keys.first.map { " \($0.symbols) gives it another name." } ?? ""
            bar.show(
                JobBarModel.Notice(
                    text: "Pasted as “\(nameOf(file))”.\(key)",
                    undo: { [weak self] in self?.operations.undo() }))
            return
        case .rename, .makeFolder, .makeFile, .writeFile:
            guard isFailed, let first else { return }
            panes.forEach { $0.expectCursor(nil) }
            operations.dismiss(job.id)
            showProblem(
                "“\(nameOf(first.path))” Could Not Be \(job.kind == .rename ? "Renamed" : "Created")",
                first.reason)
            return
        case .trash:
            let without = job.failures.filter { $0.kind == .noTrash }.map(\.path)
            if !without.isEmpty, window?.attachedSheet == nil {
                operations.dismiss(job.id)
                confirm(
                    "There Is No Trash on This Disk",
                    "Delete \(names(without)) permanently? This cannot be undone.", button: "Delete",
                    isDangerous: true
                ) { [weak self] in self?.operations.remove(without) }
                return
            }
        default:
            break
        }
        guard job.state == .done else { return }  // The bar says it.
        if !NSApplication.shared.isActive { NSApplication.shared.requestUserAttention(.informationalRequest) }
        if store.settings.showDone {
            var notice = JobBarModel.Notice(text: Texts.title(of: job))
            if operations.undoLabel != nil, job.kind != .undo {
                notice.undo = { [weak self] in self?.operations.undo() }
            }
            bar.show(notice)
        }
        // Its line is shown for a moment, and nobody has to take it out of the list.
        if job.notes.isEmpty, !bar.isListOpen { operations.dismiss(job.id) }
    }

    /// What did not work stays selected, so that the same key tries it once more.
    private func markFailed(_ paths: [String]) {
        for pane in panes {
            guard let listing = pane.table.listing else { continue }
            let ids = paths.compactMap { inside(of: pane.folder, $0) }.compactMap(listing.find)
            guard !ids.isEmpty else { continue }
            pane.table.changeMarks { listing in
                listing.markAll(.none)
                ids.forEach { listing.mark($0, true) }
            }
        }
    }

    /// Before the window closes. True if nothing is going on, or the person wants to quit anyway.
    func mayQuit() -> Bool {
        if !mayQuitNow, askAboutTexts() { return false }
        operations.look()
        let jobs = operations.jobs.count(where: \.isActive)
        let programs = terminal.running
        if mayQuitNow || (jobs == 0 && programs.isEmpty) { return true }
        guard window?.attachedSheet == nil else { return false }
        var (title, details) = ("", [String]())
        if !programs.isEmpty {
            title =
                programs.count == 1
                ? "“\(programs[0])” Is Still Running in the Terminal"
                : "\(programs.count) Programs Are Still Running in Terminals"
            details.append("Quitting ends what runs there.")
        }
        if jobs > 0 {
            title = jobs == 1 ? "One Job Is Not Finished" : "\(jobs) Jobs Are Not Finished"
            details.insert("You can resume the rest the next time you open the program.", at: 0)
        }
        confirm(title, details.joined(separator: " "), button: "Quit Now") { [weak self] in
            self?.mayQuitNow = true
            self?.endProgram()
        }
        return false
    }

    func observeFiles() {
        NotificationCenter.default.addObserver(
            self, selector: #selector(becameActive(_:)),
            name: NSApplication.didBecomeActiveNotification, object: nil)
    }

    /// Another program may have taken the clipboard; then nothing is cut any more.
    @objc private func becameActive(_ notification: Notification) { updateCut() }
}

// MARK: - Quick Look

extension MainWindowController: @preconcurrency QLPreviewPanelDataSource,
    @preconcurrency QLPreviewPanelDelegate
{
    private var isQuickLookOpen: Bool {
        QLPreviewPanel.sharedPreviewPanelExists() && QLPreviewPanel.shared().isVisible
    }

    /// `files`: the ones in the Drop Zone instead of the ones in the pane.
    func toggleQuickLook(of files: ShelfView? = nil) {
        guard let panel = QLPreviewPanel.shared() else { return }
        if !isQuickLookOpen { previewedShelf = files }
        if isQuickLookOpen {
            panel.orderOut(nil)
        } else {
            panel.makeKeyAndOrderFront(nil)
        }
    }

    /// The preview goes with the cursor.
    func selectionChanged() {
        followCursor()
        if !outside.isEmpty { forgetOutside(but: table.chosenPaths) }
        if previewedShelf?.hasKeys != true { previewedShelf = nil }
        reloadQuickLook()
    }

    func reloadQuickLook() {
        if isQuickLookOpen, QLPreviewPanel.shared().dataSource === self { QLPreviewPanel.shared().reloadData() }
    }

    nonisolated override func acceptsPreviewPanelControl(_ panel: QLPreviewPanel!) -> Bool { true }

    nonisolated override func beginPreviewPanelControl(_ panel: QLPreviewPanel!) {
        MainActor.assumeIsolated {
            QLPreviewPanel.shared().dataSource = self
            QLPreviewPanel.shared().delegate = self
        }
    }

    nonisolated override func endPreviewPanelControl(_ panel: QLPreviewPanel!) {}

    var previewed: [String] { previewedShelf?.chosen ?? table.chosenPaths }

    func numberOfPreviewItems(in panel: QLPreviewPanel!) -> Int { previewed.count }

    func previewPanel(_ panel: QLPreviewPanel!, previewItemAt index: Int) -> (any QLPreviewItem)! {
        guard previewed.indices.contains(index) else { return nil }
        let path = previewed[index]
        if previewedShelf == nil, let listing = table.listing, table.isChoicePacked {
            let chosen = listing.chosen
            if chosen.indices.contains(index), listing.isPacked(chosen[index]) {
                return outsidePreview(of: path, isPacked: true)
            }
        }
        return LookPage.isPossible(path)
            ? outsidePreview(of: path, isPacked: false) : URL(fileURLWithPath: path) as NSURL
    }

    /// What Quick Look shows of a file in an archive, or of one that it does not know: a copy or a page, as soon
    /// as there is one.
    private func outsidePreview(of path: String, isPacked: Bool) -> OutsidePreview {
        if let known = outside[path] { return known }
        let item = OutsidePreview(path)
        outside[path] = item
        let goOn = item.goOn
        Task { [weak self] in
            let taken = await Paths.inBackground {
                Result { () throws -> String in
                    let file = isPacked ? try Archives.takeOut(path, atMost: FilesOutside.largest, goOn) : path
                    return LookPage.isPossible(path) ? LookPage.place(for: file, named: nameOf(path), goOn) : file
                }
            }
            guard let self, outside[path] === item else { return }
            switch taken {
            case .success(let copy):
                item.place = URL(fileURLWithPath: copy)
                if isQuickLookOpen { QLPreviewPanel.shared().reloadData() }
            case .failure(let error as Archives.Failure) where error.isLocked && isQuickLookOpen:
                QLPreviewPanel.shared().orderOut(nil)
                askForPassword(path) { [weak self] in
                    self?.showAgain()
                    self?.toggleQuickLook()
                }
            case .failure:
                break
            }
        }
        return item
    }

    /// The person looks at something else now.
    func forgetOutside(but paths: [String] = []) {
        for (path, item) in outside where !paths.contains(path) {
            item.goOn.stop()
            outside[path] = nil
        }
    }

    /// The keys of the preview move the cursor in the list.
    func previewPanel(_ panel: QLPreviewPanel!, handle event: NSEvent!) -> Bool {
        guard let event, event.type == .keyDown, let key = Key(event),
            ["up", "down"].contains(key.name)
                || (previewedShelf == nil && table.mode == .icons && ["left", "right"].contains(key.name))
        else { return false }
        (previewedShelf?.table ?? table.keyView).keyDown(with: event)
        return true
    }

    func previewPanel(_ panel: QLPreviewPanel!, sourceFrameOnScreenFor item: (any QLPreviewItem)!)
        -> NSRect
    {
        (previewedShelf.map(\.cursorIconOnScreen) ?? table.cursorIconOnScreen) ?? .zero
    }
}

/// A file for Quick Look that has to be made first. Until then it shows that it is waiting.
final class OutsidePreview: NSObject, QLPreviewItem {
    let goOn = Archives.GoOn()
    var place: URL?
    private let name: String

    init(_ path: String) { name = nameOf(path) }

    var previewItemURL: URL! { place }
    var previewItemTitle: String! { name }
}
