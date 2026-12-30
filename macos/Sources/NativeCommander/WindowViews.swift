import AppKit
import SwiftUI

/// How the files are shown, and what the window tells beside the list about the file under the cursor: the
/// inspector at its right edge, and the preview in place of a pane.
extension MainWindowController {
    func addLookCommands() {
        func mode(_ mode: ViewMode) -> (MainWindowController) -> Void { { $0.active.setMode(mode) } }
        func isMode(_ mode: ViewMode) -> () -> Bool { { [weak self] in self?.table.mode == mode } }
        commands.add(
            "View",
            [
                command("view.icons", "as Icons", "square.grid.2x2", "cmd+1", mode(.icons)).on(isMode(.icons)),
                command("view.list", "as List", "list.bullet", "cmd+2", mode(.list)).on(isMode(.list)),
                command("view.columns", "as Columns", "rectangle.split.3x1", "cmd+3", mode(.columns))
                    .on(isMode(.columns)),
                command("view.flat", "Files of All Folders", "list.bullet.indent", "shift+cmd+e") {
                    $0.active.toggleFlat()
                }.on { [weak self] in self?.active.isFlat == true },
                nil,
                command("view.preview", "Show Preview in Other Pane", "doc.text.image", "opt+cmd+p f9") {
                    $0.showPreview(!$0.isPreviewShown)
                }.titled { [weak self] in
                    self?.isPreviewShown == true ? "Hide Preview" : "Show Preview in Other Pane"
                },
                command("view.inspector", "Show Inspector", "sidebar.right", "opt+cmd+i") {
                    $0.toggleInspector()
                }.titled { [weak self] in
                    self?.isInspectorShown == true ? "Hide Inspector" : "Show Inspector"
                },
                nil,
            ])
    }

    func makeInspector() -> NSSplitViewItem {
        let holder = NSViewController()
        holder.view = NSHostingView(rootView: InspectorPage(model: inspector))
        let item = NSSplitViewItem(inspectorWithViewController: holder)
        item.minimumThickness = 220
        item.maximumThickness = 420
        item.canCollapse = true
        item.isCollapsed = true
        // Its edge can be dragged away too.
        inspectorWatch = item.observe(\.isCollapsed) { [weak self] _, _ in
            Task { @MainActor in self?.inspectorMoved() }
        }
        return item
    }

    var isInspectorShown: Bool { inspectorItem.isCollapsed == false }

    func toggleInspector() { inspectorItem.animator().isCollapsed.toggle() }

    private func inspectorMoved() {
        lookBeside()
        saveState()
    }

    // MARK: The preview

    func makePreview() -> NSView {
        NSHostingView(
            rootView: PreviewPage(
                model: preview,
                open: { [weak self] in self?.active.activateCursor() },
                edit: { [weak self] in self?.editText(self?.preview.path) },
                endEditing: { [weak self] in self?.endEditing() },
                close: { [weak self] in self?.showPreview(false) }))
    }

    func showPreview(_ shown: Bool) {
        isPreviewShown = shown
        if shown {
            // It needs a second place beside the list.
            if panes.count < 2 {
                let index = activeIndex
                addPane()
                activate(index)
            }
            isOnePane = false
        }
        place()
        lookBeside()
        saveState()
    }

    // MARK: Following the cursor

    /// Goes after the cursor of the active pane, but not to every file that a held key runs past.
    func followCursor() {
        guard isPreviewShown || isInspectorShown else { return }
        let isFast = cursorMoved.milliseconds < FileColumns.hurry
        cursorMoved = Stopwatch()
        follow?.cancel()
        guard isFast else {
            lookBeside()
            return
        }
        follow = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(FileColumns.hurry))
            if !Task.isCancelled { self?.lookBeside() }
        }
    }

    func lookBeside() {
        guard isPreviewShown || isInspectorShown else { return }
        let path = table.cursorPath.map { joined(table.folder, $0) }
        if let editor = preview.editor {
            // What is not saved stays where it is. Otherwise the preview goes with the cursor.
            if editor.path != path, !editor.isUnsaved { preview.editor = nil }
        }
        if isPreviewShown, preview.editor == nil {
            if let path {
                preview.show(path)
            } else {
                preview.say("The file under the cursor is shown here", symbol: "doc.text.image")
            }
        }
        guard isInspectorShown else { return }
        // Twice the same picture would say nothing new.
        inspector.areContentsShown = !isPreviewShown
        let marks = table.listing?.marks
        if let marks, marks.count > 1 {
            var lines: [String] = []
            if marks.bytes > 0 { lines.append(Texts.size(marks.bytes)) }
            inspector.say("\(Texts.items(marks.count)) selected", lines, symbol: "square.on.square")
        } else {
            inspector.show(path ?? table.folder)
        }
    }
}
