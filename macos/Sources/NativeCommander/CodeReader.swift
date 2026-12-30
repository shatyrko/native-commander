import AppKit

/// The parts of a program text that get a color.
enum CodePart: Sendable {
    case keyword, string, number, comment, name, heading, removed

    /// They fit every theme of their brightness.
    var color: NSColor {
        switch self {
        case .keyword, .heading: Self.color(dark: 0xc792ea, light: 0x823fc9)
        case .string: Self.color(dark: 0x9cd69a, light: 0x1b7a34)
        case .number: Self.color(dark: 0xf2a96b, light: 0xb0540a)
        case .comment: Self.color(dark: 0x8a939b, light: 0x6b747c)
        case .name: Self.color(dark: 0x82b4ff, light: 0x1a5fc4)
        case .removed: .systemRed
        }
    }

    private static func color(dark: RGB, light: RGB) -> NSColor {
        NSColor(name: nil) { NSColor(rgb: $0.isDark ? dark : light) }
    }
}

/// How a language is written, as far as colors need that.
struct CodeLanguage: Sendable {
    var lineComments: [String] = []
    var blockStart = ""
    var blockEnd = ""
    /// Characters that begin and end a string in one line.
    var quotes = "\"'"
    /// Of strings over several lines, such as a back quote in JavaScript.
    var longQuote = ""
    var words: Set<String> = []
    var ignoresCase = false
    /// In YAML and JSON.
    var keysBeforeColon = false
    var keysBeforeEquals = false
    /// Which belong to a word besides letters, digits and _.
    var wordCharacters = ""
}

/// Finds the parts of a program text: comments, strings, numbers, words of the language and names of
/// functions. It knows no grammar, which is enough to read a file quickly.
enum CodeReader {
    typealias Found = [(range: Range<Int>, part: CodePart)]
    typealias Line = [UInt16]

    // MARK: Which language it is

    /// By the name of the file, or by its first line; nothing for a text that is not a program.
    static func language(of fileName: String, _ beginning: String) -> String? {
        let name = fileName.lowercased()
        switch name {
        case "makefile", "gnumakefile": return "make"
        case "cmakelists.txt": return "cmake"
        case "containerfile": return "docker"
        case "pkgbuild": return "shell"
        default: break
        }
        if name.hasPrefix("dockerfile") { return "docker" }
        if name.hasPrefix(".bash") || name.hasPrefix(".zsh") { return "shell" }
        if let dot = name.lastIndex(of: "."), let known = byEnding[String(name[name.index(after: dot)...])] {
            return known
        }
        if beginning.hasPrefix("#!") {
            let line = beginning.prefix { $0 != "\n" }
            if line.contains("python") { return "python" }
            if ["node", "deno", "bun"].contains(where: line.contains) { return "javascript" }
            if line.contains("ruby") || line.contains("perl") { return "ruby" }
            return line.contains("lua") ? "lua" : "shell"
        }
        let start = beginning.prefix(9).lowercased()
        return start.hasPrefix("<?xml") || start == "<!doctype" ? "markup" : nil
    }

    private static let byEnding: [String: String] = {
        let known = [
            "c": "c h cc cpp cxx hpp hh hxx m mm ino glsl frag vert comp hlsl wgsl metal", "rust": "rs",
            "javascript": "js mjs cjs jsx ts mts cts tsx qml",
            "java": "java kt kts cs scala groovy gradle dart", "go": "go", "swift": "swift", "php": "php",
            "css": "css scss sass less", "sql": "sql", "python": "py pyw pyi",
            "shell": "sh bash zsh fish ps1 bat cmd profile env pkgbuild command",
            "ruby": "rb rake gemspec pl pm r", "make": "mk mak", "cmake": "cmake", "yaml": "yaml yml",
            "toml": "toml ini cfg conf desktop service timer properties editorconfig gitconfig lock rules",
            "json": "json jsonc json5 webmanifest geojson ipynb", "lua": "lua",
            "markup": "xml html htm xhtml svg vue svelte plist ui qrc xsl xsd rss atom kml gpx csproj "
                + "storyboard xib entitlements",
            "markdown": "md markdown mdx", "diff": "diff patch",
        ]
        var map: [String: String] = [:]
        for (language, endings) in known {
            for ending in endings.split(separator: " ") { map[String(ending)] = language }
        }
        return map
    }()

    static let languages: [String: CodeLanguage] = {
        func words(_ text: String) -> Set<String> {
            Set(text.split(whereSeparator: \.isWhitespace).map(String.init))
        }
        func cLike(_ keywords: String, quotes: String = "\"'", longQuote: String = "") -> CodeLanguage {
            CodeLanguage(
                lineComments: ["//"], blockStart: "/*", blockEnd: "*/", quotes: quotes, longQuote: longQuote,
                words: words(keywords))
        }
        func hashed(_ keywords: String, longQuote: String = "") -> CodeLanguage {
            CodeLanguage(lineComments: ["#"], longQuote: longQuote, words: words(keywords))
        }
        var map: [String: CodeLanguage] = [
            "c": cLike(
                """
                alignas alignof auto bool break case catch char class co_await co_return co_yield concept const
                consteval constexpr constinit const_cast continue decltype default delete do double dynamic_cast
                else enum explicit export extern false final float for friend goto if inline int long mutable
                namespace new noexcept nullptr NULL operator override private protected public register
                reinterpret_cast requires return short signed sizeof static static_assert static_cast struct switch
                template this thread_local throw true try typedef typeid typename union unsigned using virtual void
                volatile while #include #import #define #if #ifdef #ifndef #else #elif #endif #pragma #undef #error
                @interface @implementation @protocol @property @end @class int8_t int16_t int32_t int64_t uint8_t
                uint16_t uint32_t uint64_t size_t
                """),
            "rust": cLike(
                """
                as async await break const continue crate dyn else enum extern false fn for if impl in let loop
                match mod move mut pub ref return self Self static struct super trait true type union unsafe use
                where while bool char f32 f64 i8 i16 i32 i64 i128 isize str u8 u16 u32 u64 u128 usize String Vec
                Option Some None Result Ok Err Box
                """, quotes: "\""),
            "javascript": cLike(
                """
                abstract any as async await boolean break case catch class const constructor continue debugger
                declare default delete do else enum export extends false finally for from function get if implements
                import in instanceof interface is keyof let namespace never new null number of package private
                protected public readonly return set static string super switch this throw true try type typeof
                undefined unknown var void while yield
                """, longQuote: "`"),
            "java": cLike(
                """
                abstract assert boolean break byte case catch char class const continue data default do double else
                enum extends false final finally float for fun if implements import in instanceof int interface
                internal is long native new null object open override package private protected public record return
                sealed short static string super switch synchronized this throw throws transient true try using val
                var virtual void volatile when while namespace foreach readonly async await
                """),
            "go": cLike(
                """
                break bool byte case chan const continue default defer else error fallthrough false float32 float64
                for func go goto if import int int8 int16 int32 int64 interface iota map nil package range return
                rune select string struct switch true type uint uint8 uint16 uint32 uint64 var any make len cap
                append
                """, longQuote: "`"),
            "swift": cLike(
                """
                actor any as associatedtype async await break case catch class continue convenience default defer
                deinit do else enum extension fallthrough false fileprivate final for func get guard if import in
                init inout internal is lazy let mutating nil nonisolated open operator override private protocol
                public repeat return self Self set some static struct subscript super switch throw throws true try
                typealias var weak where while
                """, quotes: "\"", longQuote: "\"\"\""),
            "php": cLike(
                """
                abstract array as break case catch class const continue declare default do echo else elseif empty
                endforeach endif extends false final finally fn for foreach function global if implements include
                instanceof interface isset match namespace new null private protected public readonly require
                require_once return static string switch throw trait true try use var void while yield
                """),
            "css": cLike(
                """
                @media @import @keyframes @font-face @supports @layer @container @property important from to auto
                none inherit initial unset flex grid block inline absolute relative fixed sticky
                """),
            "sql": cLike(
                """
                add all alter and as asc between by case check column constraint create cross default delete desc
                distinct drop else end exists false foreign from full group having if in index inner insert integer
                into is join key left like limit not null on or order outer primary references right select set table
                text then true union unique update using values varchar view when where with begin commit rollback
                """),
            "python": hashed(
                """
                and as assert async await break case class continue def del elif else except False finally for from
                global if import in is lambda match None nonlocal not or pass raise return self True try while with
                yield int str float bool list dict set tuple
                """, longQuote: "\"\"\""),
            "shell": hashed(
                """
                if then else elif fi for while until do done case esac in function return local export readonly
                declare unset shift exit set source alias echo cd test true false break continue trap eval exec begin
                end and or not switch
                """),
            "ruby": hashed(
                """
                alias and begin break case class def defined do else elsif end ensure false for if in module next nil
                not or redo rescue retry return self super then true undef unless until when while yield require
                attr_accessor attr_reader puts
                """),
            "make": hashed("ifeq ifneq ifdef ifndef else endif include define endef export override .PHONY"),
            "cmake": hashed(
                """
                if else elseif endif foreach endforeach while endwhile function endfunction macro endmacro return set
                unset option include project find_package add_executable add_library target_link_libraries
                target_include_directories install message ON OFF TRUE FALSE
                """),
            "docker": hashed(
                """
                FROM AS RUN CMD LABEL EXPOSE ENV ADD COPY ENTRYPOINT VOLUME USER WORKDIR ARG ONBUILD HEALTHCHECK
                SHELL
                """),
            "yaml": hashed("true false null yes no on off"),
            "toml": hashed("true false"),
            "json": CodeLanguage(
                lineComments: ["//"], quotes: "\"", words: ["true", "false", "null"], keysBeforeColon: true),
            "lua": CodeLanguage(
                lineComments: ["--"], blockStart: "--[[", blockEnd: "]]",
                words: words(
                    """
                    and break do else elseif end false for function goto if in local nil not or repeat return then
                    true until while
                    """)),
            // These have rules of their own.
            "markup": CodeLanguage(), "markdown": CodeLanguage(), "diff": CodeLanguage(),
        ]
        map["css"]?.wordCharacters = "-@"
        map["sql"]?.ignoresCase = true
        map["sql"]?.lineComments = ["--"]
        map["yaml"]?.keysBeforeColon = true
        map["toml"]?.keysBeforeEquals = true
        map["toml"]?.lineComments = ["#", ";"]
        return map
    }()

    // MARK: One line

    /// What is in a line without its end. `state` is that of the line before it, and becomes that of this one.
    static func read(_ line: Line, _ language: String, _ state: inout Int) -> Found {
        switch language {
        case "markup": return markup(line, &state)
        case "markdown": return markdown(line, &state)
        case "diff": return diff(line)
        default: return languages[language].map { code(line, $0, &state) } ?? []
        }
    }

    private static let usual = 0
    private static let inComment = 1
    private static let inLongString = 2
    private static let inTag = 2

    private static func isLetter(_ one: UInt16) -> Bool {
        switch one {
        case 0x30...0x39, 0x41...0x5a, 0x61...0x7a, 0x5f: true
        case 0...0x7f: false
        default: Unicode.Scalar(one)?.properties.isAlphabetic ?? true
        }
    }
    private static func isDigit(_ one: UInt16) -> Bool { 0x30...0x39 ~= one }
    private static func isSpace(_ one: UInt16) -> Bool { one == 0x20 || one == 0x09 || one == 0xa0 }
    private static func sign(_ text: Unicode.Scalar) -> UInt16 { UInt16(text.value) }

    private static func starts(_ line: Line, _ at: Int, _ mark: String) -> Bool {
        let mark = mark.utf16
        return !mark.isEmpty && line.count - at >= mark.count && zip(line[at...], mark).allSatisfy(==)
    }

    /// Where `mark` begins.
    private static func find(_ line: Line, _ mark: String, from start: Int) -> Int? {
        (start..<max(start, line.count)).first { starts(line, $0, mark) }
    }

    private static func code(_ line: Line, _ language: CodeLanguage, _ state: inout Int) -> Found {
        var found: Found = []
        var at = 0
        /// Goes on with something that may have begun in an earlier line, up to its end mark.
        func finish(_ from: Int, _ start: Int, _ end: String, _ part: CodePart, _ inside: Int) {
            let place = find(line, end, from: min(start, line.count))
            at = place.map { $0 + end.utf16.count } ?? line.count
            state = place == nil ? inside : usual
            found.append((from..<at, part))
        }
        if state == inComment {
            finish(0, 0, language.blockEnd, .comment, inComment)
        } else if state == inLongString {
            finish(0, 0, language.longQuote, .string, inLongString)
        }
        let quotes = Set(language.quotes.utf16)
        let others = Set(language.wordCharacters.utf16)
        func belongs(_ one: UInt16) -> Bool { isLetter(one) || others.contains(one) }
        /// The first sign after spaces.
        func next(_ from: Int) -> UInt16? { line[from...].first { !isSpace($0) } }
        func isFirst(_ at: Int) -> Bool { line[..<at].allSatisfy(isSpace) }

        while at < line.count {
            let letter = line[at]
            if starts(line, at, language.blockStart) {
                finish(at, at + language.blockStart.utf16.count, language.blockEnd, .comment, inComment)
                continue
            }
            if starts(line, at, language.longQuote) {
                finish(at, at + language.longQuote.utf16.count, language.longQuote, .string, inLongString)
                continue
            }
            // In a shell $# and ${a#b} are no comments, and neither is # inside of a word.
            let inWord = letter == sign("#") && at > 0 && !isSpace(line[at - 1])
            if !inWord, language.lineComments.contains(where: { starts(line, at, $0) }) {
                found.append((at..<line.count, .comment))
                break
            }
            if quotes.contains(letter) {
                var end = at + 1
                while end < line.count, line[end] != letter { end += line[end] == sign("\\") ? 2 : 1 }
                end = min(end + 1, line.count)
                let isKey = language.keysBeforeColon && next(end) == sign(":")
                found.append((at..<end, isKey ? .name : .string))
                at = end
                continue
            }
            if isDigit(letter) {
                var end = at
                while end < line.count, belongs(line[end]) || line[end] == sign(".") { end += 1 }
                found.append((at..<end, .number))
                at = end
                continue
            }
            if belongs(letter) || [sign("#"), sign("@"), sign(".")].contains(letter) {
                var end = at + 1
                while end < line.count, belongs(line[end]) { end += 1 }
                let word = String(decoding: line[at..<end], as: UTF16.self)
                let after = next(end)
                if language.words.contains(language.ignoresCase ? word.lowercased() : word) {
                    found.append((at..<end, .keyword))
                } else if after == sign("("), end - at > 1 {
                    found.append((at..<end, .name))
                } else if (language.keysBeforeColon && after == sign(":"))
                    || (language.keysBeforeEquals && after == sign("=") && isFirst(at))
                {
                    found.append((at..<end, .name))
                }
                at = end
                continue
            }
            if language.keysBeforeEquals, letter == sign("["), isFirst(at) {
                found.append((at..<line.count, .keyword))
                break
            }
            at += 1
        }
        return found
    }

    private static func markup(_ line: Line, _ state: inout Int) -> Found {
        var found: Found = []
        var at = 0
        let inside = Set("-_:.@".utf16)
        while at < line.count {
            if state == inComment {
                let end = find(line, "-->", from: at)
                let to = end.map { $0 + 3 } ?? line.count
                found.append((at..<to, .comment))
                at = to
                state = end == nil ? inComment : usual
            } else if state == inTag {
                let letter = line[at]
                var end = at + 1
                if letter == sign(">") {
                    state = usual
                } else if letter == sign("\"") || letter == sign("'") {
                    end = line[end...].firstIndex(of: letter).map { $0 + 1 } ?? line.count
                    found.append((at..<end, .string))
                } else if isLetter(letter), !isDigit(letter) {
                    while end < line.count, isLetter(line[end]) || inside.contains(line[end]) { end += 1 }
                    let isTag = at > 0 && [sign("<"), sign("/"), sign("?")].contains(line[at - 1])
                    found.append((at..<end, isTag ? .keyword : .name))
                }
                at = end
            } else {
                guard let next = line[at...].firstIndex(of: sign("<")) else { break }
                state = starts(line, next, "<!--") ? inComment : inTag
                at = state == inTag ? next + 1 : next
            }
        }
        return found
    }

    private static let inlineCode = pattern("`[^`]+`")
    private static let link = pattern("\\[[^\\]]*\\]\\([^)]*\\)")
    private static let bullet = pattern("^\\s*([-*+]|\\d+\\.)\\s")

    /// For patterns that are written here and always right.
    static func pattern(_ text: String) -> NSRegularExpression {
        do {
            return try NSRegularExpression(pattern: text)
        } catch {
            fatalError("\(text): \(error.localizedDescription)")
        }
    }

    private static func markdown(_ line: Line, _ state: inout Int) -> Found {
        let text = String(decoding: line, as: UTF16.self)
        let trimmed = text.trimmingCharacters(in: .whitespaces)
        let all = 0..<line.count
        let (isFence, isInside) = (trimmed.hasPrefix("```"), state == 1)
        state = isFence == isInside ? 0 : 1
        if isFence || isInside { return [(all, .string)] }
        if text.hasPrefix("#") { return [(all, .heading)] }
        var found: Found = trimmed.hasPrefix(">") ? [(all, .comment)] : []
        for (pattern, part) in [(link, CodePart.name), (inlineCode, .string), (bullet, .number)] {
            for match in pattern.matches(in: text, range: NSRange(location: 0, length: line.count)) {
                found.append((match.range.location..<NSMaxRange(match.range), part))
            }
        }
        return found
    }

    private static func diff(_ line: Line) -> Found {
        let all = 0..<line.count
        if starts(line, 0, "@@") { return [(all, .keyword)] }
        if ["diff ", "+++", "---"].contains(where: { starts(line, 0, $0) }) { return [(all, .name)] }
        if starts(line, 0, "+") { return [(all, .string)] }
        return starts(line, 0, "-") ? [(all, .removed)] : []
    }
}
