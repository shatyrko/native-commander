import Foundation

/// One line of Markdown taken apart.
struct MarkdownLine {
    /// What a character is. Several can be true at once.
    struct Part: OptionSet, Sendable {
        let rawValue: UInt16
        /// Only for the machine: the ** around a word, the address of a link.
        static let sign = Part(rawValue: 0x01)
        static let bold = Part(rawValue: 0x02)
        static let italic = Part(rawValue: 0x04)
        static let struck = Part(rawValue: 0x08)
        static let code = Part(rawValue: 0x10)
        static let link = Part(rawValue: 0x20)
        /// A quotation, or something that is done.
        static let pale = Part(rawValue: 0x40)
        /// The sign before an item of a list, which stays visible.
        static let bullet = Part(rawValue: 0x80)
        static let table = Part(rawValue: 0x100)
    }

    /// From 1 to 6; 0 for an ordinary line.
    private(set) var heading = 0
    /// For each character of the text in UTF-16.
    private(set) var parts: [Part]

    private static let headingSign = CodeReader.pattern("^ {0,3}(#{1,6})(?:\\s+|$)")
    private static let rule = CodeReader.pattern("^ {0,3}([-*_])(?:\\s*\\1){2,}\\s*$")
    private static let quote = CodeReader.pattern("^(?: {0,3}>\\s?)+")
    private static let item = CodeReader.pattern("^\\s*([-*+]|\\d{1,9}[.)])\\s+(\\[[ xX]\\]\\s)?")

    // What is written as code or as an address has no other signs in it, so these come first. The first group
    // is the sign before, the second is what a person reads, and the third is the sign after it.
    private static let inside: [(NSRegularExpression, Part, isWhole: Bool)] = signs.map {
        (CodeReader.pattern($0.0), $0.1, $0.2)
    }
    private static let signs: [(String, Part, Bool)] = [
        ("(?<!`)(`+)(?!`)(.+?)(?<!`)(\\1)(?!`)", .code, true),
        ("(\\\\)([!-/:-@\\[-`{-~])()", [], true),
        ("(!?\\[)([^\\[\\]]*)(\\]\\([^()]*(?:\\([^()]*\\)[^()]*)*\\))", .link, false),
        ("(<)((?:https?://|mailto:)[^<>\\s]+)(>)", .link, true),
        ("()(https?://[^\\s\\x01<>]+)()", .link, true),
        ("(\\*\\*)(?=\\S)(.+?)(?<=\\S)(\\*\\*)", .bold, false),
        ("(?<!\\w)(__)(?=\\S)(.+?)(?<=\\S)(__)(?!\\w)", .bold, false),
        ("(?<!\\*)(\\*)(?![\\s*])([^*]+?)(?<![\\s*])(\\*)(?!\\*)", .italic, false),
        ("(?<!\\w)(_)(?=\\S)([^_]+?)(?<=\\S)(_)(?!\\w)", .italic, false),
        ("(~~)(?=\\S)(.+?)(?<=\\S)(~~)", .struck, false),
    ]

    init(_ line: String) {
        let text = line as NSString
        let all = NSRange(location: 0, length: text.length)
        parts = Array(repeating: [], count: text.length)
        if Self.rule.firstMatch(in: line, range: all) != nil {
            add(all, .pale)
            return
        }
        var start = 0
        if let found = Self.headingSign.firstMatch(in: line, range: all) {
            heading = found.range(at: 1).length
            start = NSMaxRange(found.range)
            add(NSRange(location: 0, length: start), .sign)
        } else {
            if let quoted = Self.quote.firstMatch(in: line, range: all) {
                start = NSMaxRange(quoted.range)
                add(all, .pale)
                add(NSRange(location: 0, length: start), .bullet)
            }
            let rest = text.substring(from: start)
            let room = NSRange(location: 0, length: text.length - start)
            if let listed = Self.item.firstMatch(in: rest, range: room) {
                add(NSRange(location: start, length: listed.range.length), .bullet)
                let end = start + NSMaxRange(listed.range)
                let box = listed.range(at: 2)
                if box.length > 0, (rest as NSString).substring(with: box).lowercased().contains("x") {
                    add(NSRange(location: end, length: text.length - end), .pale)
                }
                start = end
            } else if line.trimmingCharacters(in: .whitespaces).hasPrefix("|") {
                add(all, .table)
            }
        }
        // It stands for what is already understood, so that nothing else is found in it. It is no letter and
        // no space.
        let rest = NSMutableString(string: line)
        func cover(_ range: NSRange) {
            guard range.length > 0 else { return }
            rest.replaceCharacters(in: range, with: String(repeating: "\u{1}", count: range.length))
        }
        cover(NSRange(location: 0, length: start))
        for (pattern, what, isWhole) in Self.inside {
            var at = 0
            while at <= rest.length,
                let match = pattern.firstMatch(
                    in: rest as String, options: [.withTransparentBounds, .withoutAnchoringBounds],
                    range: NSRange(location: at, length: rest.length - at))
            {
                add(match.range(at: 1), .sign)
                add(match.range(at: 2), what)
                add(match.range(at: 3), .sign)
                cover(match.range(at: 1))
                cover(match.range(at: 3))
                if isWhole { cover(match.range(at: 2)) }
                at = max(at + 1, NSMaxRange(match.range(at: 1)))
            }
        }
    }

    private mutating func add(_ range: NSRange, _ part: Part) {
        guard range.location != NSNotFound else { return }
        for index in range.location..<NSMaxRange(range) { parts[index].formUnion(part) }
    }
}
