import AppKit

/// The fields of a search, between the path of a pane and its list. What narrows the search down stands
/// below them as small buttons, and a click on one takes it away.
@MainActor
final class SearchBar: NSView, NSSearchFieldDelegate {
    let name = SearchField()
    let contents = SearchField()
    private let filters = NSButton()
    private let closeButton = NSButton()
    private let problem = NSTextField(labelWithString: "")
    private(set) var chips: [NSButton] = []
    private var removals: [(inout SearchQuery) -> Void] = []

    private(set) var query = SearchQuery()
    /// `isTyping` while a person is in the middle of a word.
    var onChange: (_ isTyping: Bool) -> Void = { _ in }
    var onFolder: (String) -> Void = { _ in }
    /// The keys shall go to the list.
    var onList: () -> Void = {}
    var onClose: () -> Void = {}
    var onActivate: () -> Void = {}
    /// Asks a person for extensions, beginning with these.
    var onAskForExtensions: (String, @escaping @MainActor (String) -> Void) -> Void = { _, _ in }

    private static let fieldHeight: CGFloat = 24
    private static let chipHeight: CGFloat = 20
    private static let gap: CGFloat = 6

    /// Kinds of files that people look for, by their endings.
    static let kindsOfFiles: [(title: String, symbol: String, list: String)] = [
        (
            "Pictures", "photo",
            "jpg, jpeg, png, gif, webp, avif, heic, heif, svg, bmp, tiff, tif, raw, cr2, nef, arw, dng"
        ),
        ("Videos", "film", "mp4, mkv, mov, avi, webm, m4v, mpg, mpeg, wmv"),
        ("Music", "music.note", "mp3, flac, m4a, aac, ogg, opus, wav, aiff"),
        (
            "Documents", "doc.text",
            "pdf, doc, docx, pages, odt, rtf, txt, md, xls, xlsx, numbers, ods, csv, ppt, pptx, key, odp, epub"
        ),
        ("Archives", "doc.zipper", "zip, tar, gz, tgz, bz2, xz, zst, 7z, rar, iso, dmg"),
        (
            "Source Code", "chevron.left.forwardslash.chevron.right",
            "c, h, m, mm, cpp, hpp, cc, rs, go, py, js, ts, jsx, tsx, vue, java, kt, swift, rb, php, cs, sh, "
                + "lua, sql, html, css, json, yaml, yml, toml, xml"
        ),
    ]

    override init(frame: NSRect) {
        super.init(frame: frame)
        name.placeholderString = "Name or *.pattern"
        contents.placeholderString = "Text in the Files"
        contents.searchImage = NSImage(systemSymbolName: "text.magnifyingglass", accessibilityDescription: nil)
        for field in [name, contents] {
            field.delegate = self
            field.target = self
            field.action = #selector(changed(_:))
            field.sendsSearchStringImmediately = true
            field.onFocus = { [weak self] in self?.onActivate() }
            field.setAccessibilityLabel(field.placeholderString)
            addSubview(field)
        }
        for (button, symbol, title) in [
            (filters, "line.3.horizontal.decrease.circle", "Narrow Down"),
            (closeButton, "xmark", "Close Search"),
        ] {
            button.image = NSImage(systemSymbolName: symbol, accessibilityDescription: title)
            button.isBordered = false
            button.toolTip = title
            button.target = self
            button.refusesFirstResponder = true
            addSubview(button)
        }
        filters.action = #selector(showFilters(_:))
        closeButton.action = #selector(close(_:))
        problem.textColor = .systemRed
        problem.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        problem.lineBreakMode = .byTruncatingTail
        problem.isHidden = true
        addSubview(problem)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    override var isFlipped: Bool { true }

    func show(_ query: SearchQuery) {
        self.query = query
        if name.stringValue != query.name { name.stringValue = query.name }
        if contents.stringValue != query.contents { contents.stringValue = query.contents }
        say(nil)
        updateChips()
    }

    /// Puts the keys into the field for the name or the one for the contents.
    func takeKeys(contents isContents: Bool) {
        window?.makeFirstResponder(isContents ? contents : name)
    }

    var hasKeys: Bool {
        [name, contents].contains { $0.currentEditor() != nil && $0.currentEditor() === window?.firstResponder }
    }

    /// What is wrong with the query, or nothing.
    func say(_ text: String?) {
        problem.stringValue = text ?? ""
        problem.isHidden = text == nil
    }

    private func change(_ change: (inout SearchQuery) -> Void) {
        change(&query)
        updateChips()
        onChange(false)
    }

    // MARK: What narrows it down

    private func updateChips() {
        chips.forEach { $0.removeFromSuperview() }
        (chips, removals) = ([], [])
        func add(_ isWanted: Bool, _ title: String, _ remove: @escaping (inout SearchQuery) -> Void) {
            guard isWanted else { return }
            let chip = NSButton(title: title, target: self, action: #selector(chipClicked(_:)))
            chip.bezelStyle = .accessoryBarAction
            chip.controlSize = .small
            chip.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
            chip.image = NSImage(systemSymbolName: "xmark", accessibilityDescription: "Remove")
            chip.imagePosition = .imageTrailing
            chip.imageScaling = .scaleProportionallyDown
            chip.refusesFirstResponder = true
            chip.tag = chips.count
            chips.append(chip)
            removals.append(remove)
            addSubview(chip)
        }
        let extensions = Self.kindsOfFiles.first { $0.list == query.extensions }?.title ?? query.extensions
        add(query.kinds != .all, query.kinds.title) { $0.kinds = .all }
        add(!query.extensions.isEmpty, extensions) { $0.extensions = "" }
        add(query.changed != .anyTime, query.changed.title) { $0.changed = .anyTime }
        add(query.size != .any, query.size.title) { $0.size = .any }
        add(query.isOnlyHere, "Not in the Folders Below") { $0.isOnlyHere = false }
        add(query.withHidden, "With Hidden Files") { $0.withHidden = false }
        add(query.withArchives, "In Archives Too") { $0.withArchives = false }
        add(query.skipsIgnored, "Without What Git Ignores") { $0.skipsIgnored = false }
        add(query.isCaseSensitive, "Match Case") { $0.isCaseSensitive = false }
        add(query.isRegex, "Regular Expressions") { $0.isRegex = false }
        filters.contentTintColor = chips.isEmpty ? .secondaryLabelColor : .controlAccentColor
        superview?.needsLayout = true
    }

    @objc private func chipClicked(_ sender: NSButton) {
        onActivate()
        let remove = removals[sender.tag]
        change { remove(&$0) }
    }

    @objc private func showFilters(_ sender: NSButton) {
        onActivate()
        filterMenu().popUp(positioning: nil, at: NSPoint(x: 0, y: sender.bounds.height + 4), in: sender)
    }

    func filterMenu() -> NSMenu {
        func add(_ menu: NSMenu, _ title: String, _ isOn: Bool, _ choose: @escaping (inout SearchQuery) -> Void) {
            let item = ActionItem(title) { [weak self] in self?.change { choose(&$0) } }
            item.state = isOn ? .on : .off
            menu.addItem(item)
        }
        let menu = NSMenu()
        func submenu(_ title: String) -> NSMenu {
            let item = NSMenuItem(title: title, action: nil, keyEquivalent: "")
            let submenu = NSMenu(title: title)
            item.submenu = submenu
            menu.addItem(item)
            return submenu
        }
        let query = query
        let place = submenu("Where")
        place.addItem(ActionItem("In the Home Folder") { [weak self] in self?.onFolder(NSHomeDirectory()) })
        place.addItem(ActionItem("On the Whole Mac") { [weak self] in self?.onFolder("/") })
        add(place, "Not in the Folders Below", query.isOnlyHere) { $0.isOnlyHere.toggle() }

        let what = submenu("What")
        for kinds in SearchQuery.Kinds.allCases {
            add(what, kinds.title, query.kinds == kinds) { $0.kinds = kinds }
        }
        what.addItem(.separator())
        for kind in Self.kindsOfFiles {
            add(what, kind.title, query.extensions == kind.list) {
                $0.extensions = $0.extensions == kind.list ? "" : kind.list
            }
        }
        what.addItem(
            ActionItem("Other Extensions…") { [weak self] in
                self?.onAskForExtensions(query.extensions) { text in
                    self?.change { $0.extensions = text.trimmingCharacters(in: .whitespaces) }
                }
            })
        let changed = submenu("When")
        for one in SearchQuery.Changed.allCases {
            add(changed, one.title, query.changed == one) { $0.changed = one }
        }
        let size = submenu("Size")
        for one in SearchQuery.Size.allCases { add(size, one.title, query.size == one) { $0.size = one } }
        menu.addItem(.separator())
        add(menu, "Hidden Files Too", query.withHidden) { $0.withHidden.toggle() }
        add(menu, "In Archives Too", query.withArchives) { $0.withArchives.toggle() }
        add(menu, "Without What Git Ignores", query.skipsIgnored) { $0.skipsIgnored.toggle() }
        add(menu, "Match Case", query.isCaseSensitive) { $0.isCaseSensitive.toggle() }
        add(menu, "Regular Expressions", query.isRegex) { $0.isRegex.toggle() }
        return menu
    }

    @objc private func close(_ sender: Any?) { onClose() }

    // MARK: Places

    /// Depends on the width, because the chips take as many lines as they need.
    func height(for width: CGFloat) -> CGFloat {
        let chipsHeight = placeChips(width).height
        return Self.fieldHeight + chipsHeight + (problem.isHidden ? 0 : 18) + 6
    }

    private func placeChips(_ width: CGFloat) -> (places: [NSRect], height: CGFloat) {
        var places: [NSRect] = []
        var (left, top): (CGFloat, CGFloat) = (0, Self.fieldHeight + Self.gap)
        for chip in chips {
            let needed = min(chip.intrinsicContentSize.width + 6, width)
            if left > 0, left + needed > width { (left, top) = (0, top + Self.chipHeight + 4) }
            places.append(NSRect(x: left, y: top, width: needed, height: Self.chipHeight))
            left += needed + Self.gap
        }
        return (places, chips.isEmpty ? 0 : top + Self.chipHeight - Self.fieldHeight)
    }

    override func resizeSubviews(withOldSize oldSize: NSSize) { place() }

    func place() {
        let button: CGFloat = 22
        let fields = bounds.width - 2 * button - 3 * Self.gap
        guard fields > 40 else { return }
        let first = (fields / 2).rounded()
        name.frame = NSRect(x: 0, y: 0, width: first, height: Self.fieldHeight)
        contents.frame = NSRect(
            x: first + Self.gap, y: 0, width: fields - first, height: Self.fieldHeight)
        filters.frame = NSRect(x: fields + 2 * Self.gap, y: 1, width: button, height: button)
        closeButton.frame = NSRect(x: bounds.width - button, y: 1, width: button, height: button)
        let (places, chipsHeight) = placeChips(bounds.width)
        for (chip, place) in zip(chips, places) { chip.frame = place }
        problem.frame = NSRect(
            x: 2, y: Self.fieldHeight + chipsHeight + 3, width: bounds.width - 4, height: 15)
    }

    // MARK: Keys

    @objc private func changed(_ sender: Any?) { textChanged() }

    func controlTextDidChange(_ notification: Notification) { textChanged() }

    private func textChanged() {
        guard name.stringValue != query.name || contents.stringValue != query.contents else { return }
        query.name = name.stringValue
        query.contents = contents.stringValue
        onChange(true)
    }

    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        switch selector {
        case #selector(NSResponder.insertTab(_:)) where control === name: takeKeys(contents: true)
        case #selector(NSResponder.insertBacktab(_:)): takeKeys(contents: control === name)
        case #selector(NSResponder.insertTab(_:)), #selector(NSResponder.moveDown(_:)),
            #selector(NSResponder.insertNewline(_:)):
            onList()
        case #selector(NSResponder.cancelOperation(_:)): onClose()
        default: return false
        }
        return true
    }
}

/// Says when it gets the keys, also before anything is typed.
@MainActor
final class SearchField: NSSearchField {
    var onFocus: () -> Void = {}

    var searchImage: NSImage? {
        didSet { (cell as? NSSearchFieldCell)?.searchButtonCell?.image = searchImage }
    }

    override func becomeFirstResponder() -> Bool {
        let done = super.becomeFirstResponder()
        if done { onFocus() }
        return done
    }
}
