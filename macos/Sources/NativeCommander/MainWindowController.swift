import AppKit

@MainActor
final class MainWindowController: NSWindowController, NSToolbarDelegate {
    let table = FileTable()
    private(set) var readMilliseconds = 0.0
    /// Called when a folder was read, with a message if that failed.
    var onOpened: (String?) -> Void = { _ in }

    private let filterItem = NSSearchToolbarItem(itemIdentifier: .init("filter"))
    private let status = NSTextField(labelWithString: "")
    /// Counts the calls of `openFolder`, so that a slow answer to an older one is ignored.
    private var request = 0

    init() {
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 1000, height: 700),
            styleMask: [.titled, .closable, .miniaturizable, .resizable],
            backing: .buffered, defer: false)
        super.init(window: window)

        window.contentMinSize = NSSize(width: 480, height: 240)
        window.contentView = content()
        window.toolbarStyle = .unified
        window.toolbar = toolbar()
        window.initialFirstResponder = table.tableView
        window.center()
        table.onChange = { [weak self] in self?.updateStatus() }
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("the window is made in code")
    }

    /// Reads the folder in the background and shows it when it is there.
    func openFolder(_ path: String) {
        let url = URL(fileURLWithPath: path, isDirectory: true)
        window?.title = url.lastPathComponent
        window?.representedURL = url
        status.stringValue = "Reading …"

        request += 1
        let current = request
        Task {
            let opened = await Listing.open(path: url.path)
            if current == request {
                present(opened)
            }
        }
    }

    var filterText: String {
        get { filterItem.searchField.stringValue }
        set {
            filterItem.searchField.stringValue = newValue
            table.filter(newValue)
        }
    }

    @objc func focusFilter(_ sender: Any?) {
        filterItem.beginSearchInteraction()
    }

    @objc private func filterChanged(_ sender: NSSearchField) {
        table.filter(sender.stringValue)
    }

    private func present(_ opened: Listing.Opened) {
        readMilliseconds = opened.milliseconds
        switch opened.result {
        case .success(let listing):
            table.show(listing, filter: filterText)
            window?.makeFirstResponder(table.tableView)
            onOpened(nil)
        case .failure(let failure):
            table.show(nil, filter: "")
            status.stringValue = "Cannot read this folder: \(failure.message)"
            onOpened(failure.message)
        }
    }

    private func updateStatus() {
        guard let listing = table.listing else { return }
        func time(_ milliseconds: Double) -> String {
            milliseconds.formatted(.number.precision(.fractionLength(1))) + " ms"
        }
        var parts = [
            "\(listing.total.formatted()) entries, \(listing.totalFolders.formatted()) folders"
        ]
        if !filterText.isEmpty {
            parts.append("\(listing.count.formatted()) shown")
        }
        if !listing.isComplete {
            parts.append("the folder could not be read to its end")
        }
        parts.append("read in \(time(readMilliseconds))")
        if let sorted = table.lastSortMilliseconds {
            parts.append("sorted in \(time(sorted))")
        }
        if let filtered = table.lastFilterMilliseconds {
            parts.append("filtered in \(time(filtered))")
        }
        status.stringValue = parts.joined(separator: "   ·   ")
    }

    private func content() -> NSView {
        let content = NSView()
        let list = table.scrollView
        for view in [list, status] {
            view.translatesAutoresizingMaskIntoConstraints = false
            content.addSubview(view)
        }
        status.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        status.textColor = .secondaryLabelColor
        status.lineBreakMode = .byTruncatingTail
        status.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        NSLayoutConstraint.activate([
            list.topAnchor.constraint(equalTo: content.topAnchor),
            list.leadingAnchor.constraint(equalTo: content.leadingAnchor),
            list.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            status.topAnchor.constraint(equalTo: list.bottomAnchor, constant: 6),
            status.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 12),
            status.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -12),
            status.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -6),
        ])
        return content
    }

    // MARK: NSToolbarDelegate

    private func toolbar() -> NSToolbar {
        let field = filterItem.searchField
        field.placeholderString = "Filter by name"
        field.sendsSearchStringImmediately = true
        field.target = self
        field.action = #selector(filterChanged(_:))

        let toolbar = NSToolbar(identifier: "main")
        toolbar.delegate = self
        toolbar.displayMode = .iconOnly
        return toolbar
    }

    func toolbar(
        _ toolbar: NSToolbar, itemForItemIdentifier itemIdentifier: NSToolbarItem.Identifier,
        willBeInsertedIntoToolbar flag: Bool
    ) -> NSToolbarItem? {
        itemIdentifier == filterItem.itemIdentifier ? filterItem : nil
    }

    func toolbarDefaultItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        [.flexibleSpace, filterItem.itemIdentifier]
    }

    func toolbarAllowedItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        toolbarDefaultItemIdentifiers(toolbar)
    }
}
