import AppKit

/// Gives a text its looks while somebody writes it: the colors of a program, or Markdown that looks like the
/// finished page, where only the line with the cursor shows its signs. Nothing in the text changes.
@MainActor
final class TextStyler: NSObject {
    let storage: NSTextStorage
    /// Nothing for a text without colors.
    var language: String?
    /// Markdown that looks like the finished page.
    var isPage = false
    /// Larger or smaller by so many points.
    var zoom: CGFloat = 0

    /// Lines in which the signs are visible, as a range of the text.
    private var current = NSRange(location: 0, length: 0)
    /// What was written since the last time.
    private var written: NSRange?
    /// What a line leaves for the next one, kept at its last character.
    private static let state = NSAttributedString.Key("native-commander.line")

    init(_ storage: NSTextStorage) {
        self.storage = storage
        super.init()
        NotificationCenter.default.addObserver(
            self, selector: #selector(edited(_:)), name: NSTextStorage.didProcessEditingNotification,
            object: storage)
    }

    @objc private func edited(_ notification: Notification) {
        guard storage.editedMask.contains(.editedCharacters) else { return }
        let (range, change) = (storage.editedRange, storage.changeInLength)
        if range.location < current.location { current.location = max(0, current.location + change) }
        guard let before = written else {
            written = range
            return
        }
        let end = max(NSMaxRange(before) + (range.location < NSMaxRange(before) ? change : 0), NSMaxRange(range))
        let start = min(before.location, range.location)
        written = NSRange(location: start, length: max(0, end - start))
    }

    var bodyFont: NSFont {
        isPage
            ? .systemFont(ofSize: 15 + zoom) : .monospacedSystemFont(ofSize: 12.5 + zoom, weight: .regular)
    }

    var paragraph: NSParagraphStyle {
        let style = NSMutableParagraphStyle()
        style.lineHeightMultiple = isPage ? 1.25 : 1.1
        let space = (" " as NSString).size(withAttributes: [.font: bodyFont]).width
        style.tabStops = []
        style.defaultTabInterval = 4 * space
        return style
    }

    var body: [NSAttributedString.Key: Any] {
        [.font: bodyFont, .foregroundColor: Look.now.text, .paragraphStyle: paragraph]
    }

    // MARK: When to look at which lines

    func styleAll() {
        written = nil
        storage.beginEditing()
        storage.setAttributes(body, range: NSRange(location: 0, length: storage.length))
        storage.endEditing()
        style(NSRange(location: 0, length: storage.length), isWhole: true)
    }

    /// Something was written, and `styleWritten` was not called yet.
    var isBehind: Bool { written != nil }

    /// After somebody has written something.
    func styleWritten() {
        guard let range = written else { return }
        written = nil
        style(range)
    }

    /// These lines have the cursor now.
    func setCurrent(_ selection: NSRange) {
        guard isPage else { return }
        let text = storage.mutableString
        let new = text.lineRange(for: clamped(selection))
        guard new != current else { return }
        let old = clamped(current)
        current = new
        style(old)
        style(new)
    }

    private func clamped(_ range: NSRange) -> NSRange {
        let start = min(max(0, range.location), storage.length)
        return NSRange(location: start, length: min(range.length, storage.length - start))
    }

    /// The lines of this range, and those after it as long as something is different there.
    private func style(_ range: NSRange, isWhole: Bool = false) {
        guard language != nil || isPage else {
            if !isWhole { storage.addAttributes(body, range: storage.mutableString.lineRange(for: clamped(range))) }
            return
        }
        let text = storage.mutableString
        let end = min(NSMaxRange(range), text.length)
        var at = text.lineRange(for: NSRange(location: min(range.location, text.length), length: 0)).location
        var before = at == 0 ? 0 : state(at - 1)
        storage.beginEditing()
        while at < text.length {
            let line = text.lineRange(for: NSRange(location: at, length: 0))
            let last = NSMaxRange(line) - 1
            let old = state(last)
            var now = before
            let isEnded = text.character(at: last) == 0x0a
            styleLine(NSRange(location: at, length: line.length - (isEnded ? 1 : 0)), line, &now, isWhole)
            storage.addAttribute(Self.state, value: now, range: NSRange(location: last, length: 1))
            at = NSMaxRange(line)
            before = now
            if !isWhole, at > end, now == old { break }
        }
        storage.endEditing()
    }

    private func state(_ place: Int) -> Int {
        storage.attribute(Self.state, at: place, effectiveRange: nil) as? Int ?? 0
    }

    // MARK: One line

    /// `line`: with its end.
    private func styleLine(_ range: NSRange, _ line: NSRange, _ state: inout Int, _ isFresh: Bool) {
        if isPage { return stylePage(range, line, &state) }
        guard let language else { return }
        if !isFresh { storage.addAttributes(body, range: line) }
        var letters = CodeReader.Line(repeating: 0, count: range.length)
        storage.mutableString.getCharacters(&letters, range: range)
        for (part, what) in CodeReader.read(letters, language, &state) {
            let place = NSRange(location: range.location + part.lowerBound, length: part.count)
            storage.addAttribute(.foregroundColor, value: what.color, range: place)
            if what == .heading {
                storage.addAttribute(
                    .font, value: NSFont.monospacedSystemFont(ofSize: bodyFont.pointSize, weight: .semibold),
                    range: place)
            }
        }
    }

    /// As in the finished page.
    private static let headings: [(size: CGFloat, part: CodePart)] = [
        (27, .name), (22, .keyword), (18, .string), (16, .number), (15, .name), (14, .comment),
    ]
    private enum Fence {
        static let none = 0
        static let ticks = 1
        static let waves = 2
    }

    private func stylePage(_ range: NSRange, _ line: NSRange, _ state: inout Int) {
        let look = Look.now
        let text = storage.mutableString.substring(with: range)
        let trimmed = text.trimmingCharacters(in: .whitespaces)
        let (ticks, waves) = (trimmed.hasPrefix("```"), trimmed.hasPrefix("~~~"))
        let before = state
        let isEnd = (before == Fence.ticks && ticks) || (before == Fence.waves && waves)
        let isBegin = before == Fence.none && (ticks || waves)
        if isEnd { state = Fence.none }
        if isBegin { state = ticks ? Fence.ticks : Fence.waves }
        storage.setAttributes(body, range: line)
        if before != Fence.none || isBegin {
            storage.addAttributes(
                [
                    .font: NSFont.monospacedSystemFont(ofSize: 12.5 + zoom, weight: .regular),
                    .foregroundColor: isBegin || isEnd ? look.quiet : CodePart.string.color,
                ], range: range)
            return
        }

        let parts = MarkdownLine(text)
        // The cursor behind the last letter is still in this line.
        let isCurrent =
            NSIntersectionRange(current, line).length > 0
            || (current.length == 0 && NSLocationInRange(current.location, line))
        var from = 0
        while from < parts.parts.count {
            let what = parts.parts[from]
            var to = from + 1
            while to < parts.parts.count, parts.parts[to] == what { to += 1 }
            storage.addAttributes(
                looks(of: what, heading: parts.heading, isCurrent, look),
                range: NSRange(location: range.location + from, length: to - from))
            from = to
        }
    }

    private func looks(of what: MarkdownLine.Part, heading: Int, _ isCurrent: Bool, _ look: Look)
        -> [NSAttributedString.Key: Any]
    {
        var looks: [NSAttributedString.Key: Any] = [:]
        var size = bodyFont.pointSize
        var weight = NSFont.Weight.regular
        if heading > 0 {
            let level = Self.headings[min(heading, 6) - 1]
            (size, weight) = (level.size + zoom, .semibold)
            looks[.foregroundColor] = level.part.color
        }
        if what.contains(.pale) { looks[.foregroundColor] = look.second }
        if what.contains(.bullet) { looks[.foregroundColor] = look.accent }
        if what.contains(.bold) { weight = .bold }
        if what.contains(.struck) { looks[.strikethroughStyle] = NSUnderlineStyle.single.rawValue }
        if what.contains(.link) { looks[.foregroundColor] = look.accent }
        let isMono = what.contains(.code) || what.contains(.table)
        if isMono, heading == 0 { size = 13 + zoom }
        if what.contains(.code) {
            looks[.foregroundColor] = CodePart.string.color
            looks[.backgroundColor] = look.fill
        }
        if what.contains(.sign) {
            looks[.foregroundColor] = look.quiet
            looks[.strikethroughStyle] = nil
            looks[.backgroundColor] = nil
            if !isCurrent {
                // Nothing can take a character out of a line, but it can be as small as nothing.
                looks[.foregroundColor] = NSColor.clear
                looks[.font] = NSFont.systemFont(ofSize: Self.hidden)
                return looks
            }
        }
        var font =
            isMono
            ? NSFont.monospacedSystemFont(ofSize: size, weight: weight)
            : NSFont.systemFont(ofSize: size, weight: weight)
        if what.contains(.italic) {
            let leaning = font.fontDescriptor.withSymbolicTraits(
                font.fontDescriptor.symbolicTraits.union(.italic))
            font = NSFont(descriptor: leaning, size: size) ?? font
        }
        looks[.font] = font
        return looks
    }

    /// Points.
    static let hidden: CGFloat = 0.1
}
