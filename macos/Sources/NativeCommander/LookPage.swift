import AppKit
import CNativeCommander
import UniformTypeIdentifiers
import os

/// Is asked by the core again and again while it reads a package.
private func packageGoesOn(_ context: UnsafeMutableRawPointer?) -> Bool {
    guard let context else { return true }
    return Unmanaged<Archives.GoOn>.fromOpaque(context).takeUnretainedValue().goesOn
}

/// Quick Look shows most files, but not all: of Markdown it shows the signs, of a program no colors, and of a
/// database, a book or a package nothing. For these it gets a page that this program writes.
enum LookPage {
    /// What somebody looks at instead of the file.
    enum Look: Equatable, Sendable {
        /// The file itself is right.
        case file
        case page(String)
        case model(Model3D)
    }

    /// What macOS shows better than anybody else.
    private static let ofSystem: Set<String> = [
        "html", "htm", "xhtml", "svg", "webarchive", "csv", "tsv", "txt", "text", "rtf", "rtfd", "docx", "doc",
        "dotx", "dot", "xlsx", "xls", "xltx", "pptx", "ppt", "potx", "pages", "numbers", "key", "pdf", "pkg", "dmg",
        "ics", "vcf", "eml", "stl", "obj", "usdz",
    ]
    /// Bytes of a text. The beginning of a longer one is enough for a look.
    private static let mostText = 512 << 10
    private static let mostRows = 2000
    private static let mostPictures = 60
    private static let longestLine = 4000

    /// Whether there may be a page for this file, by its name. Does not ask the disk.
    static func isPossible(_ path: String) -> Bool {
        let name = nameOf(path)
        let ending = nameParts(name).ending.lowercased()
        if ofSystem.contains(ending) { return false }
        // Before the kinds of macOS: for them, a program in TypeScript is a film.
        if CodeReader.language(of: name, "") != nil || Documents.reading(of: name) == .document { return true }
        if Model3D.isName(name) || isPackage(name) || isLog(name) { return true }
        guard !ending.isEmpty, let type = UTType(filenameExtension: ending) else { return true }
        return type.isDynamic || type.conforms(to: .text)
    }

    /// Reads the file and writes the page. Takes long.
    static func look(at file: String, named name: String, _ goOn: Archives.GoOn) -> Look {
        guard let head = read(file, at: 0, atMost: 8192), !head.isEmpty else { return .file }
        if head.starts(with: Data("%PDF-".utf8)) { return .file }
        if Model3D.isName(name) { return Model3D.open(file, goOn).map(Look.model) ?? .file }
        let isDatabase = head.starts(with: Data("SQLite format 3\0".utf8))
        if isDatabase || Documents.reading(of: name) == .document {
            return document(file, isDatabase || isSheet(name), goOn).map(written) ?? .file
        }
        if isText(head) { return text(file, name).map(written) ?? .file }
        return isPackage(name) ? package(file, name, goOn).map(written) ?? .file : .file
    }

    /// The same for the panel of Quick Look, which can only show files.
    static func place(for file: String, named name: String, _ goOn: Archives.GoOn) -> String {
        switch look(at: file, named: name, goOn) {
        case .file: return file
        case .page(let page): return page
        case .model(let model):
            let picture = model.drawn(Model3D.usual, width: 1600, height: 1200).flatMap { data(of: $0, .png) }
            return picture.flatMap { keep($0, "png") } ?? file
        }
    }

    // MARK: The files with the pages

    private static let pages = OSAllocatedUnfairLock(initialState: (number: 0, places: [String]()))
    /// Nobody looks at more of them at once.
    private static let mostPages = 24

    private static func written(_ page: String) -> Look { keep(Data(page.utf8), "html").map(Look.page) ?? .file }

    private static func keep(_ data: Data, _ ending: String) -> String? {
        let folder = joined(Archives.folderOfCopies, "pages")
        try? FileManager.default.createDirectory(atPath: folder, withIntermediateDirectories: true)
        let (place, old) = pages.withLock { state in
            state.number += 1
            let place = joined(folder, "\(state.number).\(ending)")
            state.places.append(place)
            return (place, state.places.count > mostPages ? state.places.removeFirst() : nil)
        }
        if let old { try? FileManager.default.removeItem(atPath: old) }
        return FileManager.default.createFile(atPath: place, contents: data) ? place : nil
    }

    // MARK: What a file is

    /// Never waits for something that is no file, such as a pipe.
    private static func read(_ path: String, at start: UInt64, atMost count: Int) -> Data? {
        let descriptor = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK)
        guard descriptor >= 0 else { return nil }
        let file = FileHandle(fileDescriptor: descriptor, closeOnDealloc: true)
        var facts = stat()
        guard fstat(descriptor, &facts) == 0, facts.st_mode & S_IFMT == S_IFREG else { return nil }
        do {
            try file.seek(toOffset: start)
            return try file.read(upToCount: count) ?? Data()
        } catch {
            return nil
        }
    }

    private static func isPackage(_ name: String) -> Bool {
        let bytes = Array(name.utf8)
        return nc_about_is_name(bytes, bytes.count)
    }

    private static func isSheet(_ name: String) -> Bool {
        ["ods", "ots", "fods", "xlsm", "xltm"].contains(nameParts(name).ending.lowercased())
    }

    private static let log = CodeReader.pattern("(?i)\\.log([.-][0-9]+)?$")
    private static func isLog(_ name: String) -> Bool {
        log.firstMatch(in: name, range: NSRange(location: 0, length: (name as NSString).length)) != nil
    }

    private static func isText(_ head: Data) -> Bool {
        if head.starts(with: [0xff, 0xfe]) || head.starts(with: [0xfe, 0xff]) { return true }
        if head.contains(0) { return false }
        let strange = head.count(where: { $0 < 32 && ![9, 10, 12, 13, 27].contains($0) })
        return strange * 50 <= head.count
    }

    private static func decoded(_ data: Data) -> String {
        // The last letter may have been cut in half.
        for cut in 0..<min(4, data.count) {
            if let text = String(data: data.dropLast(cut), encoding: .utf8) { return text }
        }
        var text: NSString?
        _ = NSString.stringEncoding(for: data, encodingOptions: nil, convertedString: &text, usedLossyConversion: nil)
        return text as String? ?? String(decoding: data, as: UTF8.self)
    }

    // MARK: Texts

    /// Nothing for one that macOS shows as well as this program.
    private static func text(_ path: String, _ name: String) -> String? {
        let size = ((try? FileManager.default.attributesOfItem(atPath: path))?[.size] as? UInt64) ?? 0
        let isCut = size > UInt64(mostText)
        // The newest lines of a log are at its end.
        let isFromEnd = isLog(name)
        let start = isFromEnd && isCut ? size - UInt64(mostText) : 0
        guard let data = read(path, at: start, atMost: mostText) else { return nil }
        var text = decoded(data).replacingOccurrences(of: "\r\n", with: "\n")
        if isCut { text = wholeLines(text, isFromEnd) }
        let part = isFromEnd ? "This is the end of the file." : "This is only the beginning of the file."
        let note = isCut ? part : ""
        if isFromEnd { return page(name, "<pre class=wrap>\(escaped(short(text)))</pre>", note, isFromEnd: true) }

        let language = CodeReader.language(of: name, String(text.prefix(200)))
        if language == "markdown" { return page(name, markdown(text, in: parentOf(path)), note) }
        if !isCut { text = tidy(name, text) ?? text }
        guard let language else { return page(name, "<pre class=wrap>\(escaped(short(text)))</pre>", note) }
        return page(name, "<pre>\(colored(short(text), language))</pre>", note, isWide: true)
    }

    private static func wholeLines(_ text: String, _ isFromEnd: Bool) -> String {
        if isFromEnd { return text.firstIndex(of: "\n").map { String(text[text.index(after: $0)...]) } ?? text }
        return text.lastIndex(of: "\n").map { String(text[..<$0]) } ?? text
    }

    /// A line of a megabyte would take seconds to lay out.
    private static func short(_ text: String) -> String {
        let lines = text.split(separator: "\n", omittingEmptySubsequences: false)
        guard lines.contains(where: { $0.utf8.count > longestLine }) else { return text }
        return lines.map { line in
            guard line.utf8.count > longestLine else { return String(line) }
            var (rest, parts) = (line, [Substring]())
            while !rest.isEmpty {
                parts.append(rest.prefix(longestLine))
                rest = rest.dropFirst(longestLine)
            }
            return parts.joined(separator: "\n")
        }.joined(separator: "\n")
    }

    private static func tidy(_ name: String, _ text: String) -> String? {
        let (name, text) = (Array(name.utf8), Array(text.utf8))
        let tidied = nc_text_tidy(name, name.count, text, text.count)
        defer { nc_bytes_free(tidied) }
        guard let data = tidied.data, tidied.length > 0 else { return nil }
        return String(decoding: UnsafeBufferPointer(start: data, count: tidied.length), as: UTF8.self)
    }

    static func colored(_ text: String, _ language: String) -> String {
        var (state, lines) = (0, [String]())
        for line in text.split(separator: "\n", omittingEmptySubsequences: false) {
            let letters = Array(line.utf16)
            var (html, at) = ("", 0)
            // Parts of Markdown can lie in each other, which no other language has.
            for (range, part) in CodeReader.read(letters, language, &state) where range.lowerBound >= at {
                html += escaped(String(decoding: letters[at..<range.lowerBound], as: UTF16.self))
                let inside = escaped(String(decoding: letters[range], as: UTF16.self))
                html += "<span class=\(part.rawValue)>\(inside)</span>"
                at = range.upperBound
            }
            lines.append(html + escaped(String(decoding: letters[at...], as: UTF16.self)))
        }
        return lines.joined(separator: "\n")
    }

    // MARK: Markdown and documents

    static func markdown(_ text: String, in folder: String?, pictures: [String: Data] = [:]) -> String {
        var (text, facts) = (text, "")
        // Obsidian and others keep what they know about a note at its beginning.
        if text.hasPrefix("---\n"), let end = text.range(of: "\n---\n") {
            facts = "<pre class=facts>\(escaped(String(text[..<end.lowerBound].dropFirst(4))))</pre>"
            text = String(text[end.upperBound...])
        }
        var shown = 0
        let blocks = Readme.blocks(of: text, in: folder, pictures: pictures)
        return facts
            + blocks.map { block in
                if case .picture = block { shown += 1 }
                return shown > mostPictures ? "" : html(of: block)
            }.joined(separator: "\n")
    }

    private static func html(of block: Readme.Block) -> String {
        switch block {
        case .heading(let level, let text):
            let level = min(max(level, 1), 6)
            return "<h\(level)>\(html(of: text))</h\(level)>"
        case .text(let text): return "<p>\(html(of: text))</p>"
        case .point(let depth, let mark, let text):
            return "<p class=point style=\"margin-left:\(1.8 * Double(depth + 1))em\">"
                + "<span class=mark>\(escaped(mark))</span>\(html(of: text))</p>"
        case .quote(let text): return "<blockquote>\(html(of: text))</blockquote>"
        case .code(let text): return "<pre class=code>\(escaped(text))</pre>"
        case .table(let rows):
            return table(rows.map { row in row.map { html(of: $0) } }, numbers: [])
        case .picture(let picture):
            guard let bytes = data(of: picture.image, picture.image.isOpaque ? .jpeg : .png) else { return "" }
            let kind = picture.image.isOpaque ? "jpeg" : "png"
            return "<img alt=\"\(escaped(picture.title))\" style=\"max-width:min(100%,\(picture.image.width / 2)px)\" "
                + "src=\"data:image/\(kind);base64,\(bytes.base64EncodedString())\">"
        case .line: return "<hr>"
        }
    }

    private static func html(of text: AttributedString) -> String {
        text.runs.map { run in
            var html = escaped(String(text[run.range].characters)).replacingOccurrences(of: "\n", with: "<br>")
            let how = run.inlinePresentationIntent ?? []
            if how.contains(.code) { html = "<code>\(html)</code>" }
            if how.contains(.emphasized) { html = "<em>\(html)</em>" }
            if how.contains(.stronglyEmphasized) { html = "<strong>\(html)</strong>" }
            if how.contains(.strikethrough) { html = "<s>\(html)</s>" }
            if let link = run.link, ["http", "https", "mailto"].contains(link.scheme?.lowercased()) {
                html = "<a href=\"\(escaped(link.absoluteString))\">\(html)</a>"
            }
            return html
        }.joined()
    }

    private static func table(_ rows: [[String]], numbers: Set<Int>) -> String {
        func line(_ cells: [String], _ tag: String) -> String {
            "<tr>"
                + cells.enumerated().map { index, cell in
                    "<\(tag)\(numbers.contains(index) ? " class=number" : "")>\(cell)</\(tag)>"
                }.joined() + "</tr>"
        }
        guard let head = rows.first else { return "" }
        return "<table><thead>\(line(head, "th"))</thead><tbody>"
            + rows.dropFirst().map { line($0, "td") }.joined(separator: "\n") + "</tbody></table>"
    }

    private static func document(_ file: String, _ isTables: Bool, _ goOn: Archives.GoOn) -> String? {
        do throws(Documents.Failure) {
            let document = try Documents.readForLook(file, goOn)
            let text = document.markdown
            guard !text.allSatisfy(\.isWhitespace) else { return nil }
            if isTables {
                let sheets = Sheet.all(in: text)
                if !sheets.isEmpty {
                    return page(nameOf(file), sheets.map { html(of: $0) }.joined(), "", isWide: true)
                }
            }
            let isCut = text.utf8.count > mostText
            let shown = isCut ? wholeLines(String(text.prefix(mostText)), false) : text
            let note = isCut ? "This is only the beginning of the document." : ""
            return page(nameOf(file), markdown(shown, in: nil, pictures: document.pictures), note)
        } catch {
            guard error.code == NC_ERROR_LOCKED.rawValue else { return nil }
            return page(nameOf(file), "<p class=middle>This document is protected by a password.</p>", "")
        }
    }

    // MARK: Tables

    struct Sheet: Equatable {
        /// Empty if the document has only this one.
        var name: String
        /// The first one says what is in the columns.
        var rows: [[String]] = []
        var isCut = false

        /// The tables that the core has written as Markdown.
        static func all(in markdown: String) -> [Sheet] {
            var (sheets, name, inTable) = ([Sheet](), "", 0)
            for line in markdown.split(separator: "\n", omittingEmptySubsequences: false) {
                guard !line.hasPrefix("|") else {
                    if inTable == 0 {
                        sheets.append(Sheet(name: name))
                        name = ""
                    }
                    // The line below the head has only dashes.
                    if inTable != 1 { sheets[sheets.count - 1].rows.append(cells(of: line)) }
                    inTable += 1
                    continue
                }
                inTable = 0
                if line.hasPrefix("## ") {
                    name = cells(of: line.dropFirst(3) + "|").first ?? ""
                } else if line.hasPrefix("…"), !sheets.isEmpty {
                    sheets[sheets.count - 1].isCut = true
                }
            }
            return sheets
        }

        /// Of a row such as `| a | b\|c |`.
        private static func cells(of line: Substring) -> [String] {
            var (cells, cell) = ([String](), "")
            var rest = line.hasPrefix("|") ? line.dropFirst() : line
            while let letter = rest.popFirst() {
                if letter == "\\", let next = rest.first, next.isASCII, next.isPunctuation || next.isSymbol {
                    cell.append(rest.removeFirst())
                } else if letter == "|" {
                    cells.append(cell.trimmingCharacters(in: .whitespaces))
                    cell = ""
                } else if letter == "<", rest.hasPrefix("br>") {
                    cell.append(" ")
                    rest = rest.dropFirst(3)
                } else {
                    cell.append(letter)
                }
            }
            return cells
        }

        /// Columns that are aligned to the right.
        var numbers: Set<Int> {
            Set(
                (0..<(rows.first?.count ?? 0)).filter { column in
                    let cells = rows.dropFirst().compactMap { $0.indices.contains(column) ? $0[column] : nil }
                    let filled = cells.filter { !$0.isEmpty }
                    return !filled.isEmpty && filled.allSatisfy(Self.isNumber)
                })
        }

        private static let signs = Set("+-−.,' \u{a0}\u{202f}%()€$£¥Ee")
        private static func isNumber(_ text: String) -> Bool {
            text.contains(where: \.isNumber) && text.allSatisfy { $0.isNumber || signs.contains($0) }
        }
    }

    private static func html(of sheet: Sheet) -> String {
        let rows = sheet.rows.prefix(mostRows + 1).map { $0.map(escaped) }
        let isCut = sheet.isCut || sheet.rows.count > mostRows + 1
        return (sheet.name.isEmpty ? "" : "<h3>\(escaped(sheet.name))</h3>")
            + "<div class=sheet>\(table(Array(rows), numbers: sheet.numbers))</div>"
            + (isCut ? "<p class=quiet>There are more rows.</p>" : "")
    }

    // MARK: Packages

    private static let mostParts = 60
    private static let mostNeeds = 14
    /// Then a part is enough.
    private static let patience = 3.0

    private static func package(_ file: String, _ name: String, _ goOn: Archives.GoOn) -> String? {
        let bytes = Array(file.utf8)
        var error = NcError()
        // Whoever looks at something else now has stopped the other one, and this one ends by itself.
        let patient = Archives.GoOn(atMost: patience)
        guard goOn.goesOn else { return nil }
        let raw = withExtendedLifetime(patient) {
            nc_about_read(
                bytes, bytes.count, packageGoesOn, Unmanaged.passUnretained(patient).toOpaque(), &error)
        }
        guard let raw else {
            guard error.code == NC_ERROR_LOCKED.rawValue else { return nil }
            return page(name, "<p class=middle>This archive is protected by a password.</p>", "")
        }
        defer { nc_about_free(raw) }
        return page(name, html(of: raw.pointee), "")
    }

    private static func words(_ text: NcText) -> String {
        guard let bytes = text.bytes else { return "" }
        let all = String(decoding: UnsafeBufferPointer(start: bytes, count: text.length), as: UTF8.self)
        return all.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    private static func size(_ bytes: UInt64) -> String {
        Int64(clamping: bytes).formatted(.byteCount(style: .file))
    }

    private static func counted(_ number: UInt64, _ what: String) -> String {
        number == 1 ? "1 \(what)" : "\(Int64(clamping: number).formatted()) \(what)s"
    }

    private static func kind(_ about: NcAbout) -> String {
        switch UInt32(about.sort) {
        case NC_SORT_ONE_FILE.rawValue: "Compressed file"
        case NC_SORT_DEBIAN.rawValue: "Package for Debian and Ubuntu"
        case NC_SORT_RPM.rawValue: "Package for Fedora and openSUSE"
        case NC_SORT_ARCH.rawValue: "Package for Arch Linux"
        case NC_SORT_JAVA.rawValue: "Java program"
        case NC_SORT_ANDROID.rawValue: "Android app"
        case NC_SORT_PYTHON.rawValue: "Python package"
        case NC_SORT_DISC.rawValue: "Disc image"
        default: "Archive"
        }
    }

    private static func html(of about: NcAbout) -> String {
        let (name, version) = (words(about.name), words(about.version))
        let more = about.is_cut ? "more than " : ""
        let around = about.folders == 0 ? "" : " in " + counted(about.folders, "folder")
        let much = more + counted(about.files, "file") + around
        let large = more + size(about.size)
        var html =
            name.isEmpty
            ? "<h2>\(large)</h2><p class=quiet>\(about.files == 0 && !about.is_cut ? "Nothing is in it" : much)</p>"
            : "<h2>\(escaped(name)) <span class=quiet>\(escaped(version))</span></h2>"
                + "<p class=quiet>\(kind(about))</p>"
        if about.is_locked { html += "<p class=number>Files in it are protected by a password.</p>" }
        let (summary, description) = (words(about.summary), words(about.description))
        if !summary.isEmpty { html += "<p>\(escaped(summary))</p>" }

        var facts = [
            ("Made by", words(about.maker)), ("License", words(about.license)),
            ("Web page", words(about.homepage)), ("Made for", words(about.architecture)),
        ]
        if !name.isEmpty { facts.append(("Contents", "\(large), \(much)")) }
        if about.installed > 0 { facts.append(("On the disk", size(about.installed))) }
        let needs = UnsafeBufferPointer(start: about.needs, count: about.need_count)
        if !needs.isEmpty {
            let rest = needs.count > mostNeeds ? " and \((needs.count - mostNeeds).formatted()) more" : ""
            let isPhone = UInt32(about.sort) == NC_SORT_ANDROID.rawValue
            let shown = needs.prefix(mostNeeds).map { words($0) }.joined(separator: ", ")
            facts.append((isPhone ? "May use" : "Needs", shown + rest))
        }
        let known = facts.filter { !$0.1.isEmpty }
        if !known.isEmpty {
            html += "<table class=about>"
                + known.map { "<tr><td class=quiet>\($0.0)</td><td>\(escaped($0.1))</td></tr>" }.joined()
                + "</table>"
        }
        if !description.isEmpty, description != summary { html += "<pre class=wrap>\(escaped(description))</pre>" }

        // Nobody wants to know that a package for a system has everything in "usr".
        let listsFiles = [NC_SORT_DEBIAN, NC_SORT_RPM, NC_SORT_ARCH].contains { $0.rawValue == UInt32(about.sort) }
        var (rows, all) = ([String](), UInt64(0))
        if listsFiles {
            let paths = UnsafeBufferPointer(start: about.paths, count: about.path_count)
            rows = paths.map { "<tr><td>\(escaped(words($0)))</td></tr>" }
            all = about.files
        } else {
            let parts = UnsafeBufferPointer(start: about.top, count: about.top_count)
            rows = parts.prefix(mostParts).map { part in
                "<tr><td>\(escaped(words(part.name)))\(part.is_folder ? "/" : "")</td>"
                    + "<td class=number>\(size(part.size))</td></tr>"
            }
            all = UInt64(parts.count)
        }
        guard !rows.isEmpty else { return html }
        if !name.isEmpty { html += "<h3>\(listsFiles ? "Files" : "Inside")</h3>" }
        html += "<table class=parts>\(rows.joined(separator: "\n"))</table>"
        if all > UInt64(rows.count) {
            html += "<p class=quiet>\(counted(all - UInt64(rows.count), "other"))</p>"
        }
        return html
    }

    // MARK: The page

    static func escaped(_ text: String) -> String {
        guard text.utf8.contains(where: { [0x26, 0x3c, 0x3e, 0x22].contains($0) }) else { return text }
        return text.replacingOccurrences(of: "&", with: "&amp;").replacingOccurrences(of: "<", with: "&lt;")
            .replacingOccurrences(of: ">", with: "&gt;").replacingOccurrences(of: "\"", with: "&quot;")
    }

    private static func data(of image: CGImage, _ type: UTType) -> Data? {
        let data = NSMutableData()
        guard let made = CGImageDestinationCreateWithData(
            data as CFMutableData, type.identifier as CFString, 1, nil) else {
            return nil
        }
        CGImageDestinationAddImage(made, image, [kCGImageDestinationLossyCompressionQuality: 0.85] as CFDictionary)
        return CGImageDestinationFinalize(made) ? data as Data : nil
    }

    /// Nothing in it is run or fetched, whatever the file says.
    private static func page(
        _ title: String, _ body: String, _ note: String, isWide: Bool = false, isFromEnd: Bool = false
    ) -> String {
        let note = note.isEmpty ? "" : "<p class=quiet>\(note)</p>"
        let content = isFromEnd ? note + body : body + note
        let kind = isFromEnd ? "end" : isWide ? "wide" : "text"
        return """
            <!DOCTYPE html>
            <html><head><meta charset="utf-8">
            <meta http-equiv="Content-Security-Policy" content="default-src 'none'; img-src data:; \
            style-src 'unsafe-inline'">
            <title>\(escaped(title))</title><style>\(style)</style></head>
            <body class=\(kind)><main>\(content)</main></body></html>
            """
    }

    private static let style: String = {
        func colors(_ isDark: Bool) -> String {
            CodePart.allCases.map {
                let color = isDark ? $0.colors.dark : $0.colors.light
                return ".\($0.rawValue){color:#\(String(format: "%06x", color))}"
            }.joined()
        }
        return """
            :root{color-scheme:light dark;--quiet:#6e6e73;--line:#d9d9de;--fill:#f3f3f6;--link:#0a64d6}
            \(colors(false))
            @media(prefers-color-scheme:dark){:root{--quiet:#98989f;--line:#3d3d42;--fill:#2a2a2e;--link:#6cb0ff}
            \(colors(true))}
            body{margin:0;background:Canvas;color:CanvasText;font:14px/1.55 -apple-system,sans-serif}
            main{padding:18px 22px;overflow-wrap:break-word}
            .text main{max-width:760px;margin:0 auto}
            .end{display:flex;flex-direction:column-reverse;height:100vh;overflow:auto}.end main{flex:none}
            h1,h2,h3,h4,h5,h6{line-height:1.25;margin:1.3em 0 .5em}
            h1{font-size:26px}h2{font-size:21px}h3{font-size:17px}h4,h5,h6{font-size:15px}
            main>:first-child{margin-top:0}
            p{margin:.6em 0}a{color:var(--link)}img{display:block;margin:.8em 0;height:auto}
            hr{border:0;border-top:1px solid var(--line);margin:1.4em 0}
            .point{position:relative;margin:.25em 0}
            .mark{position:absolute;right:100%;margin-right:.5em;color:var(--quiet)}
            blockquote{margin:.8em 0;padding-left:14px;border-left:3px solid var(--line);color:var(--quiet)}
            pre,code{font:12.5px/1.5 ui-monospace,Menlo,monospace}
            pre{margin:0;tab-size:4}.wrap{white-space:pre-wrap}
            code{background:var(--fill);border-radius:4px;padding:1px 4px}
            .code,.facts{background:var(--fill);border-radius:8px;padding:10px 12px;margin:.8em 0;overflow-x:auto}
            .facts{color:var(--quiet)}
            table{border-collapse:collapse;margin:.8em 0;font-size:13px}
            th,td{padding:4px 10px;text-align:left;vertical-align:top;border-bottom:1px solid var(--line)}
            th{font-weight:600}
            td.number,th.number{color:inherit;text-align:right;font-variant-numeric:tabular-nums}
            .sheet th{position:sticky;top:0;background:Canvas}.sheet td{max-width:340px}
            .about td{border:0;padding:2px 14px 2px 0}.parts{width:100%}.parts td{padding:3px 0}
            .quiet{color:var(--quiet);font-weight:400}.middle{text-align:center;margin-top:20vh}
            """
    }()
}

extension CGImage {
    fileprivate var isOpaque: Bool {
        [.none, .noneSkipFirst, .noneSkipLast].contains(alphaInfo)
    }
}
