import AppKit

/// The name of a file while it is changed in its row.
@MainActor
final class RenameField: NSTextField, NSTextFieldDelegate {
    enum Way {
        /// Return, Escape or a click somewhere else.
        case here, elsewhere
        /// Tab goes on with the next name.
        case next, previous
    }

    let path: String
    private let oldName: String
    private var isOver = false
    var isTaken: (String) -> Bool = { _ in false }
    /// The new name, or nothing if it stays as it was.
    var onEnd: (String?, Way) -> Void = { _, _ in }

    init(name: String, path: String, font: NSFont) {
        self.path = path
        oldName = name
        super.init(frame: .zero)
        // macOS stores a slash in a name as a colon, and shows it as a slash.
        stringValue = name
        self.font = font
        isBordered = true
        isBezeled = false
        drawsBackground = true
        backgroundColor = .textBackgroundColor
        focusRingType = .exterior
        usesSingleLineMode = true
        cell?.isScrollable = true
        delegate = self
        setAccessibilityLabel("New name of \(name)")
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    func begin() {
        window?.makeFirstResponder(self)
        select(part: 0)
    }

    private func select(part: Int) {
        let (base, ending) = nameParts(stringValue)
        let all = (stringValue as NSString).length
        let first = (base as NSString).length
        let range =
            switch ending.isEmpty ? 1 : part {
            case 0: NSRange(location: 0, length: first)
            case 1: NSRange(location: 0, length: all)
            default: NSRange(location: first + 1, length: all - first - 1)
            }
        currentEditor()?.selectedRange = range
    }

    /// The name without its ending, then all of it, then the ending.
    func selectNextPart() {
        guard let now = currentEditor()?.selectedRange else { return }
        let first = (nameParts(stringValue).base as NSString).length
        let all = (stringValue as NSString).length
        select(part: now.location == 0 && now.length == first ? 1 : now.length == all ? 2 : 0)
    }

    private var problem: String? {
        let name = stringValue
        if name.isEmpty { return "Type a name" }
        if name == "." || name == ".." || name.contains("/") { return "This name is not possible" }
        return isTaken(name) ? "This name is already taken" : nil
    }

    func end(accept: Bool, _ way: Way = .here) {
        guard !isOver else { return }
        let name = stringValue
        if accept, name != oldName {
            if problem != nil, way != .elsewhere {
                NSSound.beep()
                showProblem()
                return
            }
        }
        isOver = true
        let isNew = accept && name != oldName && problem == nil
        onEnd(isNew ? name : nil, way)
    }

    private func showProblem() {
        textColor = problem == nil ? .textColor : .systemRed
        toolTip = problem
    }

    func controlTextDidChange(_ notification: Notification) {
        showProblem()
    }

    func controlTextDidEndEditing(_ notification: Notification) {
        end(accept: true, .elsewhere)
    }

    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        switch selector {
        case #selector(NSResponder.insertNewline(_:)): end(accept: true)
        case #selector(NSResponder.cancelOperation(_:)): end(accept: false)
        case #selector(NSResponder.insertTab(_:)): end(accept: true, .next)
        case #selector(NSResponder.insertBacktab(_:)): end(accept: true, .previous)
        default: return false
        }
        return true
    }
}
