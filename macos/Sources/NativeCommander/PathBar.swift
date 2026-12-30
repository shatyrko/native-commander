import AppKit

/// The path of a folder with a button for each folder on the way, made of the path control of the system.
/// It can be changed into a field in which a path is typed.
@MainActor
final class PathBar: NSView, NSTextFieldDelegate {
    static let height: CGFloat = 24

    var onOpen: (String) -> Void = { _ in }
    var onMenu: (String) -> NSMenu? = { _ in nil }
    var onEditingEnd: () -> Void = {}
    var onDrop: ([String], String, Bool) -> Void = { _, _, _ in }

    private let control = PathControl()
    private var field: NSTextField?
    private(set) var path = "/"

    override init(frame: NSRect) {
        super.init(frame: frame)
        control.pathStyle = .standard
        control.controlSize = .small
        control.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        control.isEditable = false
        control.focusRingType = .none
        control.backgroundColor = .clear
        control.target = self
        control.action = #selector(clicked(_:))
        control.bar = self
        control.setAccessibilityLabel("Path")
        addSubview(control)
        registerForDraggedTypes(Drops.types)
        // The path control would take what is dropped as a new path for itself.
        control.unregisterDraggedTypes()
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    override func resizeSubviews(withOldSize oldSize: NSSize) {
        let height = control.intrinsicContentSize.height
        control.frame = NSRect(
            x: 0, y: ((bounds.height - height) / 2).rounded(), width: bounds.width, height: height)
        field?.frame = bounds.insetBy(dx: 2, dy: 1)
    }

    /// The items are made here and not by the control: it would ask for the icon of each folder, and wait.
    func show(_ path: String) {
        self.path = path
        var items: [NSPathControlItem] = []
        for folder in Self.way(to: path) {
            let item = NSPathControlItem()
            item.title = folder == "/" ? Volumes.startupName : nameOf(folder)
            items.append(item)
        }
        control.pathItems = items
        resizeSubviews(withOldSize: bounds.size)
    }

    /// "/", "/Users", "/Users/ann" for "/Users/ann".
    static func way(to path: String) -> [String] {
        var way = [path]
        while let last = way.last, last != "/" { way.append(parentOf(last)) }
        return way.reversed()
    }

    fileprivate func folder(of item: NSPathControlItem?) -> String? {
        guard let item, let index = control.pathItems.firstIndex(where: { $0 === item }) else {
            return nil
        }
        let way = Self.way(to: path)
        return way.indices.contains(index) ? way[index] : nil
    }

    @objc private func clicked(_ sender: NSPathControl) {
        let place = NSApplication.shared.currentEvent.map { control.convert($0.locationInWindow, from: nil) }
        if let folder = folder(of: control.clickedPathItem) ?? place.flatMap(control.folder(at:)) {
            onOpen(folder)
        } else if NSApplication.shared.currentEvent?.clickCount == 2 {
            startEditing()
        }
    }

    // MARK: Typing a path

    func startEditing() {
        guard field == nil else { return }
        let field = NSTextField(string: shortPath(path))
        field.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        field.controlSize = .small
        field.bezelStyle = .roundedBezel
        field.cell?.isScrollable = true
        field.cell?.usesSingleLineMode = true
        field.delegate = self
        field.setAccessibilityLabel("Path")
        self.field = field
        control.isHidden = true
        addSubview(field)
        resizeSubviews(withOldSize: bounds.size)
        window?.makeFirstResponder(field)
        field.currentEditor()?.selectAll(nil)
    }

    var isEditing: Bool { field != nil }

    private func endEditing(open: Bool, giveBackKeys: Bool) {
        guard let field else { return }
        let text = field.stringValue
        self.field = nil
        field.removeFromSuperview()
        control.isHidden = false
        if open, !text.isEmpty { onOpen(typedPath(text, from: path)) }
        if giveBackKeys { onEditingEnd() }
    }

    func controlTextDidEndEditing(_ notification: Notification) {
        endEditing(open: false, giveBackKeys: false)
    }

    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        switch selector {
        case #selector(NSResponder.insertNewline(_:)): endEditing(open: true, giveBackKeys: true)
        case #selector(NSResponder.cancelOperation(_:)): endEditing(open: false, giveBackKeys: true)
        case #selector(NSResponder.insertTab(_:)): complete(textView)
        default: return false
        }
        return true
    }

    /// Tab finishes the name of a folder, as far as it is clear.
    private func complete(_ textView: NSTextView) {
        let text = textView.string
        let full = typedPath(text.hasSuffix("/") ? text + "x" : text, from: path)
        let (parent, start) = (parentOf(full), text.hasSuffix("/") ? "" : nameOf(full))
        let names = (try? FileManager.default.contentsOfDirectory(atPath: parent)) ?? []
        let fitting = names.filter { name in
            var isFolder: ObjCBool = false
            return name.lowercased().hasPrefix(start.lowercased())
                && (!name.hasPrefix(".") || start.hasPrefix("."))
                && FileManager.default.fileExists(
                    atPath: joined(parent, name), isDirectory: &isFolder) && isFolder.boolValue
        }
        guard let first = fitting.first else {
            NSSound.beep()
            return
        }
        let common = fitting.dropFirst().reduce(first) { $0.commonPrefix(with: $1, options: .caseInsensitive) }
        guard fitting.count == 1 || common.count > start.count else {
            NSSound.beep()
            return
        }
        textView.string =
            String(text.dropLast(start.count)) + common + (fitting.count == 1 ? "/" : "")
        textView.setSelectedRange(NSRange(location: (textView.string as NSString).length, length: 0))
    }

    // MARK: Files dropped on a folder of the path

    private func target(_ info: any NSDraggingInfo) -> String {
        let point = control.convert(info.draggingLocation, from: nil)
        return control.folder(at: point) ?? path
    }

    override func draggingUpdated(_ sender: any NSDraggingInfo) -> NSDragOperation {
        Drops.operation(for: sender, into: target(sender))
    }

    override func performDragOperation(_ sender: any NSDraggingInfo) -> Bool {
        let folder = target(sender)
        return Drops.accept(sender, into: folder) { [weak self] in self?.onDrop($0, folder, $1) }
    }
}

@MainActor
private final class PathControl: NSPathControl {
    weak var bar: PathBar?

    func folder(at point: NSPoint) -> String? {
        guard let cell = cell as? NSPathCell,
            let part = cell.pathComponentCell(at: point, withFrame: bounds, in: self),
            let index = cell.pathComponentCells.firstIndex(of: part)
        else { return nil }
        let way = PathBar.way(to: bar?.path ?? "/")
        return way.indices.contains(index) ? way[index] : nil
    }

    override func menu(for event: NSEvent) -> NSMenu? {
        guard let bar else { return nil }
        return bar.onMenu(folder(at: convert(event.locationInWindow, from: nil)) ?? bar.path)
    }
}
