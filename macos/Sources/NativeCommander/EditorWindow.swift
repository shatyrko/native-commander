import AppKit
import SwiftUI

/// A text that somebody changes in a window of its own.
@MainActor
final class EditorWindow: NSWindowController, NSWindowDelegate {
    let editor: TextEditor
    private let onEnd: (EditorWindow) -> Void

    init(_ editor: TextEditor, onEnd: @escaping (EditorWindow) -> Void) {
        (self.editor, self.onEnd) = (editor, onEnd)
        let window = TextWindow(
            contentRect: NSRect(x: 0, y: 0, width: 760, height: 620),
            styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: true)
        super.init(window: window)
        window.isReleasedWhenClosed = false
        window.title = nameOf(editor.path)
        window.subtitle = shortPath(parentOf(editor.path))
        window.representedURL = URL(fileURLWithPath: editor.path)
        window.backgroundColor = Look.now.ground
        window.minSize = NSSize(width: 320, height: 200)
        window.tabbingIdentifier = "texts"
        window.delegate = self
        let holder = NSView(frame: window.contentLayoutRect)
        editor.scrollView.frame = holder.bounds
        editor.scrollView.autoresizingMask = [.width, .height]
        holder.addSubview(editor.scrollView)
        window.contentView = holder
        // Above the text, like in every other window with a document.
        let buttons = NSTitlebarAccessoryViewController()
        buttons.layoutAttribute = .trailing
        buttons.view = NSHostingView(rootView: EditorButtons(editor: editor))
        window.addTitlebarAccessoryViewController(buttons)
        editor.onEscape = {}
        editor.onChange = { [weak self] in self?.showState() }
        showState()
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("windows are made in code")
    }

    func show() {
        window?.center()
        showWindow(nil)
        window?.makeKeyAndOrderFront(nil)
        editor.takeKeys()
    }

    private func showState() { window?.isDocumentEdited = editor.isUnsaved }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        guard editor.isUnsaved else { return true }
        editor.leave { [weak self] mayGo in if mayGo { self?.close() } }
        return false
    }

    func windowWillClose(_ notification: Notification) { onEnd(self) }

    func windowDidBecomeKey(_ notification: Notification) { editor.lookAgain() }
}

/// The menu bar would close a tab with files instead.
private final class TextWindow: NSWindow {
    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        if Key(event)?.text == "cmd+w" {
            performClose(nil)
            return true
        }
        return super.performKeyEquivalent(with: event)
    }
}

private struct EditorButtons: View {
    let editor: TextEditor

    var body: some View {
        HStack(spacing: 8) { EditorTitle(editor: editor) }
            .labelStyle(.iconOnly).buttonStyle(.borderless).controlSize(.small)
            .padding(.horizontal, 10).frame(height: 28)
    }
}

extension MainWindowController {
    /// All texts that somebody changes just now.
    var editors: [TextEditor] { editorWindows.map(\.editor) + [preview.editor].compactMap { $0 } }

    /// The file at the cursor, if it is one that can be a text.
    var textAtCursor: String? {
        guard let id = table.cursorID, let row = table.listing?.entry(id), !row.isFolderLike, !table.isChoicePacked,
            let cursor = table.cursorPath
        else { return nil }
        return TextFile.mayBeText(cursor) ? joined(table.folder, cursor) : nil
    }

    /// In the preview if it is there, and otherwise in a window of its own.
    func editText(_ path: String?) {
        guard let path else { return }
        if let known = editors.first(where: { $0.path == path }) {
            editorWindows.first { $0.editor === known }?.show()
            return known.takeKeys()
        }
        let editor = TextEditor(path)
        Task { [weak self] in
            let problem = await editor.open()
            guard let self, isStarted else { return }
            if let problem { return showProblem("“\(nameOf(path))” Cannot Be Changed Here", problem) }
            let isInPreview = table.cursorPath.map { joined(table.folder, $0) } == path
            guard isPreviewShown, !isOnePane, panes.count > 1, isInPreview else { return showWindow(of: editor) }
            moveEditorOut()
            editor.onEscape = { [weak self] in self?.endEditing() }
            preview.editor = editor
            // The preview has to put it into its place before.
            DispatchQueue.main.async { editor.takeKeys() }
        }
    }

    private func showWindow(of editor: TextEditor) {
        let window = EditorWindow(editor) { [weak self] closed in
            self?.editorWindows.removeAll { $0 === closed }
            self?.lookBeside()
        }
        editorWindows.append(window)
        window.show()
    }

    /// The preview goes away or gets another text. What is not saved gets a window, so nothing is lost and
    /// nobody has to be asked.
    func moveEditorOut() {
        guard let editor = preview.editor else { return }
        preview.editor = nil
        if editor.isUnsaved { showWindow(of: editor) }
    }

    /// Back from writing to reading.
    func endEditing() {
        guard let editor = preview.editor else { return }
        editor.leave { [weak self] mayGo in
            guard let self, mayGo, preview.editor === editor else { return }
            preview.editor = nil
            active.takeKeys()
            lookBeside()
        }
    }

    /// Before the program ends. True if there is something that the person has to decide first.
    func askAboutTexts() -> Bool {
        let unsaved = editors.filter(\.isUnsaved)
        guard !unsaved.isEmpty, let window else { return false }
        guard window.attachedSheet == nil else { return true }
        let alert = NSAlert()
        alert.messageText =
            unsaved.count == 1
            ? "Do You Want to Save the Changes in “\(nameOf(unsaved[0].path))”?"
            : "Do You Want to Save the Changes in \(unsaved.count) Texts?"
        alert.informativeText = "Your changes are lost if you don’t save them."
        alert.addButton(withTitle: unsaved.count == 1 ? "Save" : "Save All")
        alert.addButton(withTitle: "Cancel").keyEquivalent = "\u{1b}"
        alert.addButton(withTitle: "Don’t Save")
        alert.beginSheetModal(for: window) { [weak self] answer in
            DispatchQueue.main.async {
                switch answer {
                case .alertFirstButtonReturn: self?.save(unsaved)
                case .alertThirdButtonReturn:
                    unsaved.forEach { $0.forget() }
                    self?.endProgram()
                default: break
                }
            }
        }
        return true
    }

    /// One after the other. If one of them fails, the program stays.
    private func save(_ unsaved: [TextEditor]) {
        guard let first = unsaved.first else { return endProgram() }
        first.save { [weak self] isSaved in if isSaved { self?.save(Array(unsaved.dropFirst())) } }
    }
}
