import AppKit

/// Favorites, disks and recent folders, as the list at the side that every Mac program has.
@MainActor
final class Sidebar: NSViewController {
    final class Entry {
        let title: String
        let path: String
        let symbol: String
        /// Its number among the favorites.
        var favorite: Int?
        var isEjectable = false
        var detail = ""
        /// It has no path as long as it is not connected.
        var server: Server?

        init(title: String, path: String, symbol: String) {
            self.title = title
            self.path = path
            self.symbol = symbol
        }
    }

    final class Section {
        let title: String
        var entries: [Entry] = []

        init(_ title: String) { self.title = title }
    }

    private(set) var sections: [Section] = []
    private var volumes: [Volume] = []
    private let store: Store
    let outline = SidebarOutline()
    private var folder = ""

    var onOpen: (String) -> Void = { _ in }
    var onConnect: (Server) -> Void = { _ in }
    var onMenu: (Entry) -> NSMenu? = { _ in nil }
    var onDrop: ([String], String, Bool) -> Void = { _, _, _ in }
    var onKeysReturned: () -> Void = {}
    /// The name of a disk and where it is.
    var onEject: (String, String) -> Void = { _, _ in }

    /// The rows of the favorites, while one is dragged to another place.
    private static let favoriteType = NSPasteboard.PasteboardType("local.native-commander.favorite")

    init(store: Store) {
        self.store = store
        super.init(nibName: nil, bundle: nil)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    override func loadView() {
        let column = NSTableColumn(identifier: .init("place"))
        outline.addTableColumn(column)
        outline.outlineTableColumn = column
        outline.headerView = nil
        outline.style = .sourceList
        outline.rowSizeStyle = .default
        outline.floatsGroupRows = false
        outline.dataSource = self
        outline.delegate = self
        outline.target = self
        outline.action = #selector(clicked(_:))
        outline.sidebar = self
        outline.registerForDraggedTypes(Drops.types + [Self.favoriteType])
        outline.setAccessibilityLabel("Places")
        let scroll = NSScrollView(frame: NSRect(x: 0, y: 0, width: 200, height: 400))
        scroll.documentView = outline
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.drawsBackground = false
        view = scroll
        looksChanged()

        let center = NSWorkspace.shared.notificationCenter
        for name in [
            NSWorkspace.didMountNotification, NSWorkspace.didUnmountNotification,
            NSWorkspace.didRenameVolumeNotification,
        ] {
            center.addObserver(self, selector: #selector(volumesChanged(_:)), name: name, object: nil)
        }
        rebuild()
        volumesChanged(nil)
    }

    func looksChanged() {
        guard let scroll = viewIfLoaded as? NSScrollView else { return }
        let side = Look.now.side
        scroll.drawsBackground = side != nil
        scroll.backgroundColor = side ?? .clear
    }

    @objc private func volumesChanged(_ notification: Notification?) {
        Task { [weak self] in await self?.look() }
    }

    /// Which disks there are now.
    func look() async {
        let volumes = await Volumes.all()
        guard volumes != self.volumes else { return }
        self.volumes = volumes
        rebuild()
    }

    /// The first one to which the address of a server leads.
    func disk(of server: Server) -> Volume? {
        volumes.first { $0.address.map { Servers.isSame(server.address, mounted: $0) } ?? false }
    }

    // MARK: What is in it

    func rebuild() {
        let favorites = Section("Favorites")
        for (index, favorite) in store.settings.favorites.enumerated() {
            let title = favorite.name.isEmpty ? Pane.title(of: favorite.path) : favorite.name
            let entry = Entry(
                title: title, path: favorite.path, symbol: Self.symbol(of: favorite.path))
            entry.favorite = index
            favorites.entries.append(entry)
        }
        let locations = Section("Locations")
        let cloud = joined(NSHomeDirectory(), "Library/Mobile Documents/com~apple~CloudDocs")
        if FileManager.default.fileExists(atPath: cloud) {
            locations.entries.append(Entry(title: "iCloud Drive", path: cloud, symbol: "icloud"))
        }
        let servers = store.settings.servers
        for volume in volumes {
            let known = servers.first { $0.name != "" && disk(of: $0) == volume }
            let entry = Entry(title: known?.name ?? volume.name, path: volume.path, symbol: volume.symbol)
            entry.isEjectable = volume.isEjectable
            entry.detail = volume.free.map { "\(Texts.size($0)) free" } ?? ""
            if let address = volume.address {
                let kept = servers.first { Servers.isSame($0.address, mounted: address) }
                entry.server = kept ?? Server(address: address)
                entry.detail = kept?.address ?? address
            }
            locations.entries.append(entry)
        }
        for server in servers where disk(of: server) == nil {
            let entry = Entry(title: server.title, path: "", symbol: "network")
            entry.server = server
            entry.detail = server.address + "\nNot connected"
            locations.entries.append(entry)
        }
        let recent = Section("Recent")
        if store.settings.recentShown {
            recent.entries = store.state.recent.prefix(8).map {
                Entry(title: Pane.title(of: $0), path: $0, symbol: "clock")
            }
        }
        let folded = Set(sections.filter { !outline.isItemExpanded($0) }.map(\.title))
        sections = [favorites, locations, recent].filter { !$0.entries.isEmpty }
        outline.reloadData()
        for section in sections where !folded.contains(section.title) { outline.expandItem(section) }
        show(folder)
    }

    var entries: [Entry] { sections.flatMap(\.entries) }

    private static func symbol(of path: String) -> String {
        let home = NSHomeDirectory()
        switch path {
        case home: return "house"
        case "/": return "internaldrive"
        case "/Applications": return "square.grid.3x3"
        default: break
        }
        guard parentOf(path) == home else { return "folder" }
        return [
            "Desktop": "menubar.dock.rectangle", "Documents": "doc", "Downloads": "arrow.down.circle",
            "Pictures": "photo", "Movies": "film", "Music": "music.note", "Applications": "square.grid.3x3",
        ][nameOf(path)] ?? "folder"
    }

    /// Selects the entry of the folder that is open, if there is one.
    func show(_ folder: String) {
        self.folder = folder
        guard isViewLoaded else { return }
        let entry = folder.isEmpty ? nil : entries.first { $0.path == folder }
        let row = entry.map { outline.row(forItem: $0) } ?? -1
        if row >= 0 {
            outline.selectRowIndexes([row], byExtendingSelection: false)
        } else {
            outline.deselectAll(nil)
        }
    }

    @objc private func clicked(_ sender: Any?) {
        if let entry = outline.item(atRow: outline.clickedRow) as? Entry { open(entry) }
    }

    func open(_ entry: Entry) {
        if let server = entry.server, entry.path.isEmpty { onConnect(server) } else { onOpen(entry.path) }
        onKeysReturned()
    }

    fileprivate func openSelected() {
        if let entry = outline.item(atRow: outline.selectedRow) as? Entry { open(entry) }
    }

    func takeKeys() {
        view.window?.makeFirstResponder(outline)
        if outline.selectedRow < 0, let first = entries.first {
            outline.selectRowIndexes([outline.row(forItem: first)], byExtendingSelection: false)
        }
    }

    func eject(_ entry: Entry) { onEject(entry.title, entry.path) }

    var hasEjectable: Bool { volumes.contains(where: \.isEjectable) }

    /// The disk that a person means: the line with the keys, or the one of a folder, or the only one there is.
    func diskToEject(near folder: String) -> Volume? {
        let disks = volumes.filter(\.isEjectable)
        if view.window?.firstResponder === outline, let entry = outline.item(atRow: outline.selectedRow) as? Entry,
            let disk = disks.first(where: { $0.path == entry.path })
        {
            return disk
        }
        let around = disks.filter { isInside(folder, disk: $0.path) }.max { $0.path.count < $1.path.count }
        return around ?? (disks.count == 1 ? disks.first : nil)
    }

    @objc fileprivate func ejectClicked(_ sender: NSButton) {
        if let entry = outline.item(atRow: outline.row(for: sender)) as? Entry { eject(entry) }
    }

    // MARK: Changing the favorites

    func addFavorite(_ path: String, at index: Int? = nil) {
        var favorites = store.settings.favorites
        guard !favorites.contains(where: { $0.path == path }) else { return }
        favorites.insert(Favorite(path: path), at: min(index ?? favorites.count, favorites.count))
        store.settings.favorites = favorites
    }
}

extension Sidebar: NSOutlineViewDataSource, NSOutlineViewDelegate {
    func outlineView(_ outlineView: NSOutlineView, numberOfChildrenOfItem item: Any?) -> Int {
        item == nil ? sections.count : (item as? Section)?.entries.count ?? 0
    }

    func outlineView(_ outlineView: NSOutlineView, child index: Int, ofItem item: Any?) -> Any {
        if let section = item as? Section { return section.entries[index] }
        return sections[index]
    }

    func outlineView(_ outlineView: NSOutlineView, isItemExpandable item: Any) -> Bool {
        item is Section
    }

    func outlineView(_ outlineView: NSOutlineView, isGroupItem item: Any) -> Bool {
        item is Section
    }

    func outlineView(_ outlineView: NSOutlineView, shouldSelectItem item: Any) -> Bool {
        item is Entry
    }

    func outlineView(_ outlineView: NSOutlineView, viewFor tableColumn: NSTableColumn?, item: Any)
        -> NSView?
    {
        let isSection = item is Section
        let identifier = NSUserInterfaceItemIdentifier(isSection ? "section" : "entry")
        let cell =
            outlineView.makeView(withIdentifier: identifier, owner: nil) as? SidebarCell
            ?? SidebarCell(identifier: identifier, isSection: isSection)
        if let section = item as? Section {
            cell.textField?.stringValue = section.title
        } else if let entry = item as? Entry {
            cell.textField?.stringValue = entry.title
            cell.imageView?.image = NSImage(
                systemSymbolName: entry.symbol, accessibilityDescription: nil)
            let path = entry.path.isEmpty ? "" : shortPath(entry.path)
            cell.toolTip = [path, entry.detail].filter { !$0.isEmpty }.joined(separator: "\n")
            cell.imageView?.alphaValue = entry.path.isEmpty ? 0.5 : 1
            cell.eject.isHidden = !entry.isEjectable
            cell.eject.target = self
            cell.eject.action = #selector(ejectClicked(_:))
        }
        return cell
    }

    // MARK: Dragging

    func outlineView(_ outlineView: NSOutlineView, pasteboardWriterForItem item: Any)
        -> (any NSPasteboardWriting)?
    {
        guard let index = (item as? Entry)?.favorite else { return nil }
        let written = NSPasteboardItem()
        written.setString(String(index), forType: Self.favoriteType)
        return written
    }

    func outlineView(
        _ outlineView: NSOutlineView, validateDrop info: any NSDraggingInfo,
        proposedItem item: Any?, proposedChildIndex index: Int
    ) -> NSDragOperation {
        let isFavorites = (item as? Section) === sections.first && index >= 0
        if info.draggingPasteboard.string(forType: Self.favoriteType) != nil {
            return isFavorites ? .move : []
        }
        if let entry = item as? Entry, index < 0 {
            return entry.path.isEmpty ? [] : Drops.operation(for: info, into: entry.path)
        }
        // Between two favorites: a folder becomes one itself.
        var isFolder: ObjCBool = false
        let folders = Drops.paths(info).filter {
            FileManager.default.fileExists(atPath: $0, isDirectory: &isFolder) && isFolder.boolValue
        }
        return isFavorites && !folders.isEmpty ? .link : []
    }

    func outlineView(
        _ outlineView: NSOutlineView, acceptDrop info: any NSDraggingInfo, item: Any?,
        childIndex index: Int
    ) -> Bool {
        if let from = info.draggingPasteboard.string(forType: Self.favoriteType).flatMap(Int.init) {
            var favorites = store.settings.favorites
            guard favorites.indices.contains(from), index >= 0 else { return false }
            let moved = favorites.remove(at: from)
            favorites.insert(moved, at: min(from < index ? index - 1 : index, favorites.count))
            store.settings.favorites = favorites
            return true
        }
        if let entry = item as? Entry, index < 0 {
            return Drops.accept(info, into: entry.path) { [weak self] in
                self?.onDrop($0, entry.path, $1)
            }
        }
        for (place, path) in Drops.paths(info).enumerated() { addFavorite(path, at: index + place) }
        return true
    }
}

/// A row of the sidebar: a picture, a name, and for sticks and network folders a button to eject them.
private final class SidebarCell: NSTableCellView {
    let eject = NSButton()

    init(identifier: NSUserInterfaceItemIdentifier, isSection: Bool) {
        super.init(frame: .zero)
        self.identifier = identifier
        let text = NSTextField(labelWithString: "")
        text.lineBreakMode = .byTruncatingMiddle
        text.translatesAutoresizingMaskIntoConstraints = false
        addSubview(text)
        textField = text
        NSLayoutConstraint.activate([
            text.centerYAnchor.constraint(equalTo: centerYAnchor)
        ])
        if isSection {
            NSLayoutConstraint.activate([
                text.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 2),
                text.trailingAnchor.constraint(lessThanOrEqualTo: trailingAnchor),
            ])
            return
        }
        let picture = NSImageView()
        picture.translatesAutoresizingMaskIntoConstraints = false
        addSubview(picture)
        imageView = picture
        eject.image = NSImage(systemSymbolName: "eject.fill", accessibilityDescription: "Eject")
        eject.isBordered = false
        eject.imageScaling = .scaleProportionallyDown
        eject.contentTintColor = .secondaryLabelColor
        eject.translatesAutoresizingMaskIntoConstraints = false
        addSubview(eject)
        text.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        NSLayoutConstraint.activate([
            picture.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 2),
            picture.centerYAnchor.constraint(equalTo: centerYAnchor),
            picture.widthAnchor.constraint(equalToConstant: 20),
            text.leadingAnchor.constraint(equalTo: picture.trailingAnchor, constant: 5),
            eject.leadingAnchor.constraint(greaterThanOrEqualTo: text.trailingAnchor, constant: 4),
            eject.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -4),
            eject.centerYAnchor.constraint(equalTo: centerYAnchor),
            eject.widthAnchor.constraint(equalToConstant: 14),
        ])
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }
}

@MainActor
final class SidebarOutline: NSOutlineView {
    fileprivate weak var sidebar: Sidebar?

    override func keyDown(with event: NSEvent) {
        switch Key(event)?.text {
        case "return", "enter", "space": sidebar?.openSelected()
        case "escape", "tab": sidebar?.onKeysReturned()
        default: super.keyDown(with: event)
        }
    }

    override func menu(for event: NSEvent) -> NSMenu? {
        let row = row(at: convert(event.locationInWindow, from: nil))
        return (item(atRow: row) as? Sidebar.Entry).flatMap { sidebar?.onMenu($0) }
    }
}
