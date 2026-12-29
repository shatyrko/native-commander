import AppKit

/// A field and a list below it that gets shorter with every letter: for folders and for commands.
@MainActor
final class Palette: NSPanel, NSTextFieldDelegate, NSTableViewDataSource, NSTableViewDelegate {
    struct Item {
        let title: String
        let detail: String
        let key: String
        let symbol: String
        let run: @MainActor () -> Void
    }

    private let field = NSTextField()
    private let table = NSTableView()
    private let find: (String) -> [Item]
    private(set) var items: [Item] = []
    private var isDone = false

    private static let size = NSSize(width: 560, height: 380)

    init(placeholder: String, find: @escaping (String) -> [Item]) {
        self.find = find
        super.init(
            contentRect: NSRect(origin: .zero, size: Self.size),
            styleMask: [.titled, .fullSizeContentView], backing: .buffered, defer: false)
        titleVisibility = .hidden
        titlebarAppearsTransparent = true
        isMovableByWindowBackground = true
        isReleasedWhenClosed = false
        animationBehavior = .utilityWindow

        let back = NSVisualEffectView(frame: NSRect(origin: .zero, size: Self.size))
        back.material = .menu
        back.state = .active
        contentView = back

        field.placeholderString = placeholder
        field.font = .systemFont(ofSize: 20)
        field.isBordered = false
        field.drawsBackground = false
        field.focusRingType = .none
        field.delegate = self
        field.setAccessibilityLabel(placeholder)
        field.frame = NSRect(x: 18, y: Self.size.height - 44, width: Self.size.width - 36, height: 28)
        back.addSubview(field)
        let line = NSBox(frame: NSRect(x: 0, y: Self.size.height - 55, width: Self.size.width, height: 1))
        line.boxType = .separator
        back.addSubview(line)

        let column = NSTableColumn(identifier: .init("item"))
        table.addTableColumn(column)
        table.headerView = nil
        table.style = .inset
        table.rowHeight = 38
        table.backgroundColor = .clear
        table.refusesFirstResponder = true
        table.dataSource = self
        table.delegate = self
        table.target = self
        table.action = #selector(clicked(_:))
        let scroll = NSScrollView(
            frame: NSRect(x: 0, y: 0, width: Self.size.width, height: Self.size.height - 56))
        scroll.documentView = table
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.drawsBackground = false
        back.addSubview(scroll)
        column.width = scroll.contentSize.width - 20
        look()
    }

    override var canBecomeKey: Bool { true }

    func open(over window: NSWindow) {
        let place = window.frame
        setFrameOrigin(
            NSPoint(
                x: (place.midX - frame.width / 2).rounded(),
                y: (place.maxY - frame.height - min(120, place.height / 5)).rounded()))
        window.addChildWindow(self, ordered: .above)
        makeKeyAndOrderFront(nil)
        makeFirstResponder(field)
    }

    private func done() {
        guard !isDone else { return }
        isDone = true
        let window = parent
        window?.removeChildWindow(self)
        orderOut(nil)
        window?.makeKey()
    }

    /// A click somewhere else.
    override func resignKey() {
        super.resignKey()
        done()
    }

    var text: String {
        get { field.stringValue }
        set {
            field.stringValue = newValue
            look()
        }
    }

    private func look() {
        items = find(field.stringValue)
        table.reloadData()
        if !items.isEmpty {
            table.selectRowIndexes([0], byExtendingSelection: false)
            table.scrollRowToVisible(0)
        }
    }

    func runSelected() {
        guard items.indices.contains(table.selectedRow) else {
            NSSound.beep()
            return
        }
        let item = items[table.selectedRow]
        done()
        item.run()
    }

    @objc private func clicked(_ sender: Any?) { runSelected() }

    func controlTextDidChange(_ notification: Notification) { look() }

    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        switch selector {
        case #selector(NSResponder.moveDown(_:)): move(1)
        case #selector(NSResponder.moveUp(_:)): move(-1)
        case #selector(NSResponder.insertNewline(_:)): runSelected()
        case #selector(NSResponder.cancelOperation(_:)): done()
        default: return false
        }
        return true
    }

    private func move(_ by: Int) {
        guard !items.isEmpty else { return }
        let row = min(max(0, table.selectedRow + by), items.count - 1)
        table.selectRowIndexes([row], byExtendingSelection: false)
        table.scrollRowToVisible(row)
    }

    // MARK: The list

    func numberOfRows(in tableView: NSTableView) -> Int { items.count }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let identifier = NSUserInterfaceItemIdentifier("item")
        let cell =
            tableView.makeView(withIdentifier: identifier, owner: nil) as? PaletteCell
            ?? PaletteCell(identifier: identifier)
        cell.show(items[row])
        return cell
    }

    /// How well a title fits the letters that were typed; 0 if not at all. The start of a word counts more
    /// than its middle.
    static func score(_ text: String, _ title: String) -> Int {
        guard !text.isEmpty else { return 1 }
        let (text, title) = (Array(text.lowercased()), Array(title.lowercased()))
        if title.starts(with: text) { return 1000 - title.count }
        var (place, score, run) = (0, 0, 0)
        for (index, letter) in title.enumerated() where place < text.count {
            if letter == text[place] {
                let startsWord = index == 0 || !title[index - 1].isLetter
                run += 1
                score += startsWord ? 40 : run * 8
                place += 1
            } else {
                run = 0
            }
        }
        return place == text.count ? max(1, 300 + score - title.count) : 0
    }
}

private final class PaletteCell: NSTableCellView {
    private let detail = NSTextField(labelWithString: "")
    private let key = NSTextField(labelWithString: "")

    init(identifier: NSUserInterfaceItemIdentifier) {
        super.init(frame: .zero)
        self.identifier = identifier
        let title = NSTextField(labelWithString: "")
        title.lineBreakMode = .byTruncatingMiddle
        textField = title
        detail.lineBreakMode = .byTruncatingMiddle
        detail.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        detail.textColor = .secondaryLabelColor
        key.textColor = .secondaryLabelColor
        key.alignment = .right
        let picture = NSImageView()
        picture.contentTintColor = .secondaryLabelColor
        imageView = picture
        [picture, title, detail, key].forEach(addSubview)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    func show(_ item: Palette.Item) {
        textField?.stringValue = item.title
        detail.stringValue = item.detail
        key.stringValue = item.key
        imageView?.image = NSImage(systemSymbolName: item.symbol, accessibilityDescription: nil)
        place()
    }

    override func resizeSubviews(withOldSize oldSize: NSSize) { place() }

    private func place() {
        let right = key.stringValue.isEmpty ? 0 : ceil(key.intrinsicContentSize.width) + 12
        let width = bounds.width - 44 - right
        imageView?.frame = NSRect(x: 8, y: (bounds.height - 20) / 2, width: 22, height: 20)
        let hasDetail = !detail.stringValue.isEmpty
        textField?.frame = NSRect(x: 38, y: hasDetail ? 18 : 10, width: width, height: 17)
        detail.frame = NSRect(x: 38, y: 3, width: width, height: 15)
        key.frame = NSRect(x: bounds.width - right, y: 10, width: max(0, right - 8), height: 17)
    }
}
