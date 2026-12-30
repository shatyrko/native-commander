import AppKit
import SwiftUI

/// Where somebody changes a text file, in the preview or in a window of its own. Program texts have their
/// colors, and Markdown looks like the finished page. Reading and writing happen in the background; nothing is
/// lost if one of them fails.
@MainActor
@Observable
final class TextEditor {
    let path: String
    private(set) var isOpen = false
    /// Somebody has written something that is not on the disk.
    private(set) var isChanged = false
    private(set) var isSaving = false
    /// A page of Markdown, which can also be shown as it is written.
    private(set) var isMarkdown = false
    var isSource = false { didSet { if isSource != oldValue { restyle() } } }

    @ObservationIgnored let scrollView = NSScrollView()
    @ObservationIgnored let textView: EditorTextView
    /// Escape.
    @ObservationIgnored var onEscape: () -> Void = {}
    /// Something is unsaved now, or nothing is any more.
    @ObservationIgnored var onChange: () -> Void = {}

    @ObservationIgnored private let storage: NSTextStorage
    @ObservationIgnored private let styler: TextStyler
    @ObservationIgnored private var file: TextFile?
    @ObservationIgnored private var saved: NSString = ""
    @ObservationIgnored private var language: String?
    /// What one step to the right is in this text.
    @ObservationIgnored private var step = "    "
    @ObservationIgnored private var revision = 0
    @ObservationIgnored private var waiting: [(Bool) -> Void] = []
    @ObservationIgnored private var wantsKeys = false

    /// The same for all texts, until the program ends.
    private static var zoom: CGFloat = 0
    /// Characters. Coloring a longer text would hold up the window.
    private static let mostColored = 400_000
    private static let longestPage = 200_000

    init(_ path: String) {
        self.path = path
        let storage = NSTextStorage()
        self.storage = storage
        styler = TextStyler(storage)
        let layout = NSLayoutManager()
        layout.allowsNonContiguousLayout = true
        storage.addLayoutManager(layout)
        let container = NSTextContainer(size: NSSize(width: 100, height: CGFloat.greatestFiniteMagnitude))
        container.widthTracksTextView = true
        layout.addTextContainer(container)
        textView = EditorTextView(frame: NSRect(x: 0, y: 0, width: 100, height: 100), textContainer: container)
        textView.editor = self
        scrollView.documentView = textView
        scrollView.hasVerticalScroller = true
        scrollView.autohidesScrollers = true
        scrollView.borderType = .noBorder
        scrollView.drawsBackground = false
        styler.zoom = Self.zoom
    }

    /// Whether anybody would miss something.
    var isUnsaved: Bool { isChanged || isSaving }
    var isPage: Bool { isMarkdown && !isSource }
    var text: String { storage.string }
    var window: NSWindow? { textView.window }

    /// In the preview it may take a moment until it is in the window. Then it takes them there.
    func takeKeys() {
        wantsKeys = window == nil
        window?.makeFirstResponder(textView)
    }

    fileprivate func cameIntoWindow() {
        if wantsKeys { takeKeys() }
    }

    // MARK: Reading

    /// Reads the file. Gives back why that is not possible.
    func open() async -> String? {
        switch await read() {
        case .success(let read):
            take(read)
            return nil
        case .failure(let problem): return problem.message
        }
    }

    private typealias Read = (file: TextFile, text: String)

    private func read() async -> Result<Read, TextFile.Problem> {
        let path = path
        return await Paths.inBackground {
            do throws(TextFile.Problem) {
                return .success(try TextFile.open(path))
            } catch {
                return .failure(error)
            }
        }
    }

    private func take(_ read: Read, at place: Int = 0) {
        file = read.file
        saved = read.text as NSString
        let length = saved.length
        language =
            length > Self.mostColored
            ? nil : CodeReader.language(of: nameOf(path), String(read.text.prefix(200)))
        isMarkdown = language == "markdown" && length <= Self.longestPage
        step = Self.step(of: read.text)
        storage.setAttributedString(NSAttributedString(string: read.text))
        textView.undo.removeAllActions()
        restyle()
        isOpen = true
        updateChanged()
        let start = NSRange(location: min(place, length), length: 0)
        textView.setSelectedRange(start)
        textView.scrollRangeToVisible(start)
    }

    /// Tabs, or so many spaces, as the text already does it.
    private static let indented = CodeReader.pattern("(?m)^(\\t| {2,8})\\S")
    private static func step(of text: String) -> String {
        let all = NSRange(location: 0, length: (text as NSString).length)
        guard let first = indented.firstMatch(in: text, range: all) else { return "    " }
        return (text as NSString).substring(with: first.range(at: 1))
    }

    /// As long as nothing is unsaved, the text follows the file.
    func lookAgain() {
        guard let file, !isUnsaved else { return }
        Task { [weak self] in
            guard await Paths.inBackground({ file.isOutdated }), let self else { return }
            let new = await read()
            // Somebody may have begun to write in the meantime.
            guard self.file === file, !isUnsaved, case .success(let read) = new else { return }
            if read.text == text {
                self.file = read.file
            } else {
                take(read, at: textView.selectedRange().location)
            }
        }
    }

    // MARK: Writing

    fileprivate func textChanged() {
        revision += 1
        styler.styleWritten()
        selectionChanged()
        updateChanged()
    }

    private func updateChanged() {
        let now = storage.length != saved.length || !storage.mutableString.isEqual(to: saved as String)
        guard now != isChanged else { return }
        isChanged = now
        onChange()
    }

    fileprivate func selectionChanged() {
        // While a text changes, there may be places in the selection that do not exist any more.
        if isOpen, !styler.isBehind { styler.setCurrent(textView.selectedRange()) }
    }

    /// `done` hears whether everything is on the disk now. What is wrong is told to the person.
    func save(_ done: @escaping (Bool) -> Void = { _ in }) {
        guard file != nil else { return done(false) }
        waiting.append(done)
        if isSaving { return }
        if isChanged { write() } else { finish(true) }
    }

    private func write(anyway: Bool = false) {
        guard let file else { return finish(false) }
        isSaving = true
        onChange()
        // A copy that stays as it is.
        let (text, now) = (String(storage.string), revision)
        Task { [weak self] in
            let problem = await Paths.inBackground { file.save(text, anyway: anyway) }
            self?.written(text, now, problem)
        }
    }

    private func written(_ text: String, _ then: Int, _ problem: TextFile.Problem?) {
        isSaving = false
        guard let problem else {
            saved = text as NSString
            updateChanged()
            onChange()
            // Somebody may have gone on writing in the meantime.
            if revision != then, !waiting.isEmpty, isChanged { write() } else { finish(true) }
            return
        }
        onChange()
        if problem.isChanged {
            ask(
                "Somebody Else Has Changed “\(nameOf(path))”",
                "It has another text on the disk now. If you save yours, that one is lost.",
                ["Save Mine", "Cancel", "Read the Other One"], isDangerous: true
            ) { [weak self] answer in
                guard let self else { return }
                switch answer {
                case 0: write(anyway: true)
                case 2: readOther()
                default: finish(false)
                }
            }
        } else if problem.isGone {
            ask(
                "“\(nameOf(path))” Is Not There Any More",
                "It was moved or deleted while you were writing. Saving makes it again in the same place.",
                ["Save", "Cancel"]
            ) { [weak self] answer in
                if answer == 0 { self?.write(anyway: true) } else { self?.finish(false) }
            }
        } else {
            ask(
                "The Text Cannot Be Saved",
                "\(problem.message)\n\nThe file has its old text, and yours is still here.", ["OK"]
            ) { [weak self] _ in self?.finish(false) }
        }
    }

    /// Mine is lost, and that is what the person wants.
    private func readOther() {
        finish(false)
        Task { [weak self] in
            guard let self, case .success(let read) = await read() else { return }
            take(read, at: textView.selectedRange().location)
        }
    }

    private func finish(_ isSaved: Bool) {
        let all = waiting
        waiting = []
        all.forEach { $0(isSaved) }
    }

    /// Nobody has to miss what is not saved.
    func forget() {
        saved = String(storage.string) as NSString
        updateChanged()
    }

    /// `done` hears whether it may go away now: nothing is unsaved, or the person does not want it.
    func leave(_ done: @escaping (Bool) -> Void) {
        guard isUnsaved else { return done(true) }
        ask(
            "Do You Want to Save the Changes in “\(nameOf(path))”?", "Your changes are lost if you don’t save them.",
            ["Save", "Cancel", "Don’t Save"]
        ) { [weak self] answer in
            switch answer {
            case 0: self?.save(done)
            case 2:
                self?.forget()
                done(true)
            default:
                self?.takeKeys()
                done(false)
            }
        }
    }

    /// The first answer is the one of Return, unless it is dangerous.
    private func ask(
        _ title: String, _ detail: String, _ answers: [String], isDangerous: Bool = false,
        _ done: @escaping (Int) -> Void
    ) {
        guard var host = window else { return done(1) }
        while let next = host.attachedSheet { host = next }
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = detail
        for (index, answer) in answers.enumerated() {
            let button = alert.addButton(withTitle: answer)
            if answer == "Cancel" { button.keyEquivalent = "\u{1b}" }
            if index == 0, isDangerous {
                button.hasDestructiveAction = true
                button.keyEquivalent = ""
            }
        }
        alert.beginSheetModal(for: host) { answer in
            let number = answer.rawValue - NSApplication.ModalResponse.alertFirstButtonReturn.rawValue
            // The next question can only come when this one has gone.
            DispatchQueue.main.async { done(number) }
        }
    }

    // MARK: How it looks

    /// Also after the theme has changed.
    func restyle() {
        let look = Look.now
        styler.isPage = isPage
        styler.language = language
        styler.zoom = Self.zoom
        textView.font = styler.bodyFont
        textView.textColor = look.text
        textView.insertionPointColor = look.accent
        textView.defaultParagraphStyle = styler.paragraph
        textView.typingAttributes = styler.body
        textView.textContainerInset = isPage ? NSSize(width: 18, height: 14) : NSSize(width: 6, height: 8)
        let isWrapped = language == nil || language == "markdown"
        scrollView.hasHorizontalScroller = !isWrapped
        textView.isHorizontallyResizable = !isWrapped
        textView.autoresizingMask = isWrapped ? [.width] : [.width, .height]
        textView.textContainer?.widthTracksTextView = isWrapped
        if isWrapped {
            textView.setFrameSize(NSSize(width: scrollView.contentSize.width, height: textView.frame.height))
        } else {
            textView.textContainer?.size = NSSize(
                width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
        }
        styler.styleAll()
        styler.setCurrent(textView.selectedRange())
    }

    /// 0 for the usual size.
    fileprivate func zoom(_ by: CGFloat) {
        Self.zoom = by == 0 ? 0 : min(max(Self.zoom + by, -4), 20)
        restyle()
    }

    // MARK: Writing with some help

    private static let space = CodeReader.pattern("^\\s*")
    private static let item = CodeReader.pattern(
        "^(\\s*)(?:([-*+])|(\\d{1,9})([.)]))(\\s+)(\\[[ xX]\\]\\s+)?")

    /// A new line begins below the one before it, and goes on with a list.
    fileprivate func beginLine() {
        let (text, chosen) = (storage.mutableString, textView.selectedRange())
        var (start, contentsEnd) = (0, 0)
        text.getLineStart(
            &start, end: nil, contentsEnd: &contentsEnd, for: NSRange(location: chosen.location, length: 0))
        let before = text.substring(with: NSRange(location: start, length: chosen.location - start))
        let all = NSRange(location: 0, length: (before as NSString).length)
        func part(_ match: NSTextCheckingResult, _ group: Int) -> String {
            let range = match.range(at: group)
            return range.location == NSNotFound ? "" : (before as NSString).substring(with: range)
        }
        var beginning = Self.space.firstMatch(in: before, range: all).map { part($0, 0) } ?? ""
        if isMarkdown, chosen.length == 0, let listed = Self.item.firstMatch(in: before, range: all) {
            if listed.range.length == all.length, chosen.location == contentsEnd {
                // Nobody has written anything into the last item, so the list is at its end.
                textView.insertText("", replacementRange: NSRange(location: start, length: all.length))
                return
            }
            let number = Int(part(listed, 3)).map { String($0 + 1) + part(listed, 4) }
            beginning = part(listed, 1) + (number ?? part(listed, 2)) + part(listed, 5)
            if !part(listed, 6).isEmpty { beginning += "[ ] " }
        }
        textView.insertText("\n" + beginning, replacementRange: chosen)
    }

    /// One step for all lines that are selected, or a step where the cursor is.
    fileprivate func indent(_ more: Bool) {
        let (text, chosen) = (storage.mutableString, textView.selectedRange())
        let range = text.lineRange(for: chosen)
        let all = text.substring(with: range)
        var lines = all.components(separatedBy: "\n")
        let isEnded = lines.count > 1 && lines.last?.isEmpty == true
        if isEnded { lines.removeLast() }
        if more, lines.count <= 1 { return textView.insertText(step, replacementRange: chosen) }
        let spaces = step == "\t" ? 4 : step.count
        lines = lines.map { line in
            if more { return line.isEmpty ? line : step + line }
            if line.hasPrefix("\t") { return String(line.dropFirst()) }
            return String(line.dropFirst(min(spaces, line.prefix { $0 == " " }.count)))
        }
        let new = lines.joined(separator: "\n") + (isEnded ? "\n" : "")
        guard new != all else { return }
        textView.insertText(new, replacementRange: range)
        let length = (new as NSString).length - (isEnded ? 1 : 0)
        // Whoever had only a cursor keeps only a cursor.
        let cursor = max(range.location, chosen.location - ((all as NSString).length - (new as NSString).length))
        textView.setSelectedRange(
            chosen.length == 0
                ? NSRange(location: cursor, length: 0) : NSRange(location: range.location, length: length))
    }

    /// Puts a sign around the selection or the word at the cursor, or takes it away again.
    fileprivate func surround(_ sign: String) {
        let (text, chosen) = (storage.mutableString, textView.selectedRange())
        let line = text.lineRange(for: NSRange(location: chosen.location, length: 0))
        var (from, to) = (chosen.location, NSMaxRange(chosen))
        func isLetter(_ at: Int) -> Bool {
            guard let one = Unicode.Scalar(text.character(at: at)) else { return true }
            return one == "_" || CharacterSet.alphanumerics.contains(one)
        }
        if from == to {
            while from > line.location, isLetter(from - 1) { from -= 1 }
            while to < NSMaxRange(line), isLetter(to) { to += 1 }
        }
        // More than one line cannot be bold together.
        guard to <= NSMaxRange(line), !text.substring(with: NSRange(location: from, length: to - from)).contains("\n")
        else { return }
        let star = (sign as NSString).character(at: 0)
        let size = (sign as NSString).length
        var (before, after) = (0, 0)
        while from - before > line.location, text.character(at: from - before - 1) == star { before += 1 }
        while to + after < NSMaxRange(line), text.character(at: to + after) == star { after += 1 }
        // *one* is italic, **two** is bold, and ***three*** is both.
        let stars = min(before, after)
        let isThere = stars == 3 || stars == size
        let inner = text.substring(with: NSRange(location: from, length: to - from))
        if isThere {
            textView.insertText(
                inner, replacementRange: NSRange(location: from - size, length: to - from + 2 * size))
        } else {
            textView.insertText(sign + inner + sign, replacementRange: NSRange(location: from, length: to - from))
        }
        textView.setSelectedRange(NSRange(location: from + (isThere ? -size : size), length: to - from))
    }
}

final class EditorTextView: NSTextView {
    fileprivate weak var editor: TextEditor?
    /// Of its own, so that nothing of it is left when the text goes away.
    let undo = UndoManager()

    override init(frame: NSRect, textContainer: NSTextContainer?) {
        super.init(frame: frame, textContainer: textContainer)
        isRichText = false
        importsGraphics = false
        allowsUndo = true
        usesFindBar = true
        isIncrementalSearchingEnabled = true
        drawsBackground = false
        isVerticallyResizable = true
        minSize = .zero
        maxSize = NSSize(width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
        // A program text must stay what somebody has written.
        isAutomaticQuoteSubstitutionEnabled = false
        isAutomaticDashSubstitutionEnabled = false
        isAutomaticTextReplacementEnabled = false
        isAutomaticSpellingCorrectionEnabled = false
        isAutomaticLinkDetectionEnabled = false
        isAutomaticDataDetectionEnabled = false
        isContinuousSpellCheckingEnabled = false
        isGrammarCheckingEnabled = false
        smartInsertDeleteEnabled = false
        setAccessibilityLabel("Text")
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("editors are made in code")
    }

    override var undoManager: UndoManager? { undo }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        // The window is still busy with putting it there.
        DispatchQueue.main.async { [weak self] in self?.editor?.cameIntoWindow() }
    }

    override func didChangeText() {
        super.didChangeText()
        editor?.textChanged()
    }

    override func setSelectedRanges(
        _ ranges: [NSValue], affinity: NSSelectionAffinity, stillSelecting stillSelectingFlag: Bool
    ) {
        super.setSelectedRanges(ranges, affinity: affinity, stillSelecting: stillSelectingFlag)
        editor?.selectionChanged()
    }

    override func becomeFirstResponder() -> Bool {
        let has = super.becomeFirstResponder()
        if has { editor?.lookAgain() }
        return has
    }

    override func insertNewline(_ sender: Any?) { editor?.beginLine() }
    override func insertTab(_ sender: Any?) { editor?.indent(true) }
    override func insertBacktab(_ sender: Any?) { editor?.indent(false) }

    override func cancelOperation(_ sender: Any?) {
        if enclosingScrollView?.isFindBarVisible == true {
            enclosingScrollView?.isFindBarVisible = false
        } else {
            editor?.onEscape()
        }
    }

    private func find(_ action: NSTextFinder.Action) {
        let item = NSMenuItem()
        item.tag = action.rawValue
        performTextFinderAction(item)
    }

    /// The menu bar has the same keys for files, so the text takes its own ones first.
    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        guard let editor, window?.firstResponder === self, let key = Key(event) else {
            return super.performKeyEquivalent(with: event)
        }
        switch key.text {
        case "cmd+s": editor.save()
        case "cmd+z": undo.undo()
        case "shift+cmd+z": undo.redo()
        case "cmd+a": selectAll(nil)
        case "cmd+c": copy(nil)
        case "cmd+x": cut(nil)
        case "cmd+v", "opt+shift+cmd+v": pasteAsPlainText(nil)
        case "cmd+b" where editor.isMarkdown: editor.surround("**")
        case "cmd+i" where editor.isMarkdown: editor.surround("*")
        case "cmd+f": find(.showFindInterface)
        case "cmd+g": find(.nextMatch)
        case "shift+cmd+g": find(.previousMatch)
        case "opt+cmd+f": find(.showReplaceInterface)
        case "cmd+=", "shift+cmd+=", "cmd++": editor.zoom(1)
        case "cmd+-": editor.zoom(-1)
        case "cmd+0": editor.zoom(0)
        default:
            if let number = Int(key.name.dropFirst()), key.name.hasPrefix("f"), (2...8).contains(number) {
                // It would copy or delete a file.
                return true
            }
            guard Self.motions.contains(key.name), key.worksEverywhere else {
                return super.performKeyEquivalent(with: event)
            }
            interpretKeyEvents([event])
        }
        return true
    }

    private static let motions: Set<String> = [
        "up", "down", "left", "right", "home", "end", "pageup", "pagedown", "delete", "forwarddelete",
    ]
}

/// Shows the text of an editor in a view of SwiftUI.
struct EditorView: NSViewRepresentable {
    let editor: TextEditor

    func makeNSView(context: Context) -> NSView {
        let view = NSView()
        editor.scrollView.frame = view.bounds
        editor.scrollView.autoresizingMask = [.width, .height]
        view.addSubview(editor.scrollView)
        return view
    }

    func updateNSView(_ view: NSView, context: Context) {}
}
