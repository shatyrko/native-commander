import AppKit
import SwiftUI

/// What a folder says about itself beside its files: how many there are, and its README.
struct FolderBrief: Sendable, Equatable {
    var folders = 0
    var files = 0
    var readme: Readme?

    /// Reads the folder, which may be in an archive.
    static func read(_ path: String) async -> FolderBrief? {
        await Paths.inBackground {
            guard let listing = try? Listing(path: path) else { return nil }
            let folders = listing.totalFolders
            var brief = FolderBrief(folders: folders, files: listing.total - folders)
            let found = Readme.names.lazy.compactMap { listing.find($0) }.first
            if let id = found, let name = listing.entry(id)?.name, listing.entry(id)?.isFolderLike == false {
                let file = joined(path, name)
                if listing.archive.isEmpty {
                    brief.readme = Readme(name, at: file, in: path)
                } else if listing.isQuick(id), let copy = try? Archives.takeOut(file, atMost: Readme.most) {
                    brief.readme = Readme(name, at: copy, in: nil)
                }
            }
            return brief
        }
    }
}

/// The text with which a folder introduces itself, in the parts that stand below each other.
struct Readme: Sendable, Equatable {
    /// A picture is never changed after it was read.
    struct Picture: @unchecked Sendable, Equatable {
        let image: CGImage
        let title: String

        static func == (one: Picture, other: Picture) -> Bool {
            one.title == other.title && one.image.width == other.image.width
                && one.image.height == other.image.height
        }
    }

    enum Block: Sendable, Equatable {
        case heading(Int, AttributedString)
        case text(AttributedString)
        /// Without a mark it goes on with the point before it.
        case point(depth: Int, mark: String, AttributedString)
        case quote(AttributedString)
        case code(String)
        case table([[AttributedString]])
        case picture(Picture)
        case line
    }

    let name: String
    let blocks: [Block]

    static let names = [
        "README.md", "Readme.md", "readme.md", "README.markdown", "README", "README.txt", "Readme.txt",
        "readme.txt", "README.rst",
    ]
    /// A longer one is a book, and a folder shows only its beginning.
    static let most: UInt64 = 128 << 10
    private static let mostPicture = 32 << 20

    init(_ name: String, _ blocks: [Block]) { (self.name, self.blocks) = (name, blocks) }

    /// `folder` is where its pictures and links begin; nothing in an archive.
    init?(_ name: String, at path: String, in folder: String?) {
        guard let file = FileHandle(forReadingAtPath: path) else { return nil }
        defer { try? file.close() }
        guard var data = try? file.read(upToCount: Int(Self.most) + 1), !data.contains(0) else { return nil }
        if data.count > Self.most, let end = data.lastIndex(of: UInt8(ascii: "\n")) { data = data[..<end] }
        let text = String(decoding: data, as: UTF8.self).replacingOccurrences(of: "\r\n", with: "\n")
        guard !text.allSatisfy(\.isWhitespace) else { return nil }
        self.name = name
        let isMarkdown = ["md", "markdown"].contains((name as NSString).pathExtension.lowercased())
        blocks = isMarkdown ? Self.blocks(of: text, in: folder) : [.code(text)]
    }

    /// `pictures` are those of a document, by the names in its text.
    static func blocks(of markdown: String, in folder: String?, pictures: [String: Data] = [:]) -> [Block] {
        let base = folder.map { URL(fileURLWithPath: $0, isDirectory: true) }
        let options = AttributedString.MarkdownParsingOptions(
            interpretedSyntax: .full, failurePolicy: .returnPartiallyParsedIfPossible)
        guard let text = try? AttributedString(markdown: markdown, options: options, baseURL: base) else {
            return [.code(markdown)]
        }
        var maker = Maker(folder: folder, given: pictures)
        for (intent, range) in text.runs[\.presentationIntent] {
            maker.add(text[range], intent?.components ?? [])
        }
        maker.endTable()
        return maker.blocks
    }

    /// Makes parts out of the runs of a text, one after the other.
    private struct Maker {
        let folder: String?
        let given: [String: Data]
        var blocks: [Block] = []
        private var point: Int?
        private var table: (id: Int, row: Int, rows: [[AttributedString]])?

        init(folder: String?, given: [String: Data]) { (self.folder, self.given) = (folder, given) }

        mutating func add(_ part: AttributedSubstring, _ kinds: [PresentationIntent.IntentType]) {
            let (text, pictures) = Self.words(of: part)
            let isEmpty = text.characters.allSatisfy(\.isWhitespace)
            if let table = kinds.first(where: { if case .table = $0.kind { true } else { false } }) {
                addCell(text, kinds, table)
                return
            }
            endTable()
            for kind in kinds {
                switch kind.kind {
                case .header(let level):
                    if !isEmpty { blocks.append(.heading(level, text)) }
                    addPictures(pictures)
                    return
                case .codeBlock:
                    var code = String(text.characters)
                    while code.hasSuffix("\n") { code.removeLast() }
                    blocks.append(.code(code))
                    return
                case .thematicBreak:
                    blocks.append(.line)
                    return
                default: break
                }
            }
            if !isEmpty { addText(text, kinds) }
            addPictures(pictures)
        }

        private mutating func addText(_ text: AttributedString, _ kinds: [PresentationIntent.IntentType]) {
            // The innermost comes first.
            for (index, kind) in kinds.enumerated() {
                switch kind.kind {
                case .listItem(let ordinal):
                    var (depth, isOrdered) = (0, false)
                    for outer in kinds[index...] {
                        if outer.kind == .orderedList || outer.kind == .unorderedList {
                            if depth == 0 { isOrdered = outer.kind == .orderedList }
                            depth += 1
                        }
                    }
                    let isNew = point != kind.identity
                    point = kind.identity
                    let mark = isNew ? isOrdered ? "\(ordinal)." : "•" : ""
                    blocks.append(.point(depth: max(0, depth - 1), mark: mark, text))
                    return
                case .blockQuote:
                    blocks.append(.quote(text))
                    return
                default: break
                }
            }
            blocks.append(.text(text))
        }

        private mutating func addCell(
            _ text: AttributedString, _ kinds: [PresentationIntent.IntentType],
            _ whole: PresentationIntent.IntentType
        ) {
            guard case .table(let columns) = whole.kind else { return }
            if table?.id != whole.identity {
                endTable()
                table = (whole.identity, -1, [])
            }
            var (row, column) = (-1, 0)
            for kind in kinds {
                switch kind.kind {
                case .tableHeaderRow, .tableRow: row = kind.identity
                case .tableCell(let index): column = index
                default: break
                }
            }
            if table?.row != row || table?.rows.isEmpty == true {
                table?.row = row
                table?.rows.append(Array(repeating: AttributedString(), count: columns.count))
            }
            guard let last = table?.rows.indices.last, column < columns.count else { return }
            table?.rows[last][column] = text
        }

        mutating func endTable() {
            if let table { blocks.append(.table(table.rows)) }
            table = nil
        }

        /// Only files that are here: nobody should learn from a server that this folder was looked at.
        private mutating func addPictures(_ pictures: [(URL, String)]) {
            for (url, title) in pictures {
                var image: CGImage?
                if let data = given[url.relativeString.removingPercentEncoding ?? url.relativeString] {
                    image = CGImageSourceCreateWithData(data as CFData, nil).flatMap(Self.picture)
                } else if folder != nil, url.isFileURL {
                    image = Self.picture(at: url)
                }
                if let image { blocks.append(.picture(.init(image: image, title: title))) }
            }
        }

        private static func picture(at url: URL) -> CGImage? {
            let facts = try? url.resourceValues(forKeys: [.fileSizeKey, .isRegularFileKey])
            guard facts?.isRegularFile == true, facts?.fileSize ?? .max <= mostPicture else { return nil }
            return CGImageSourceCreateWithURL(url as CFURL, nil).flatMap(picture)
        }

        private static func picture(_ source: CGImageSource) -> CGImage? {
            let options: [CFString: Any] = [
                kCGImageSourceCreateThumbnailFromImageAlways: true,
                kCGImageSourceCreateThumbnailWithTransform: true,
                kCGImageSourceThumbnailMaxPixelSize: 1600,
            ]
            return CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary)
        }

        /// The text without the marks of a web page, and the pictures that stood in it.
        private static func words(of part: AttributedSubstring) -> (AttributedString, [(URL, String)]) {
            var (text, pictures) = (AttributedString(), [(URL, String)]())
            for run in part.runs {
                let how = run.inlinePresentationIntent ?? []
                if let url = run.imageURL {
                    pictures.append((url, String(part[run.range].characters)))
                } else if how.contains(.softBreak) {
                    text += AttributedString(" ")
                } else if how.contains(.lineBreak) {
                    text += AttributedString("\n")
                } else if !how.contains(.inlineHTML), !how.contains(.blockHTML) {
                    var words = AttributedString(part[run.range])
                    words.presentationIntent = nil
                    text += words
                }
            }
            return (text, pictures)
        }
    }
}

struct ReadmeView: View {
    let readme: Readme
    /// A click on a link to a file.
    let wanted: (String) -> Void

    var body: some View {
        LazyVStack(alignment: .leading, spacing: 9) {
            ForEach(Array(readme.blocks.enumerated()), id: \.offset) { _, block in view(of: block) }
        }
        .textSelection(.enabled)
        .environment(
            \.openURL,
            OpenURLAction { url in
                if ["http", "https", "mailto"].contains(url.scheme?.lowercased()) { return .systemAction }
                // A place in this text begins with the folder too.
                if url.isFileURL, url.fragment == nil { wanted(Paths.of(url.standardizedFileURL)) }
                return .handled
            })
    }

    @ViewBuilder
    private func view(of block: Readme.Block) -> some View {
        switch block {
        case .heading(let level, let text):
            Text(text)
                .font(level == 1 ? .title2.bold() : level == 2 ? .title3.bold() : .headline)
                .padding(.top, level < 3 ? 8 : 4)
                .accessibilityAddTraits(.isHeader)
        case .text(let text):
            Text(text).lineSpacing(2)
        case .point(let depth, let mark, let text):
            HStack(alignment: .firstTextBaseline, spacing: 6) {
                Text(mark).foregroundStyle(.secondary).frame(minWidth: 16, alignment: .trailing)
                Text(text).lineSpacing(2)
            }
            .padding(.leading, CGFloat(depth) * 20)
        case .quote(let text):
            Text(text).foregroundStyle(.secondary).padding(.leading, 12)
                .overlay(alignment: .leading) { Capsule().fill(.quaternary).frame(width: 3) }
        case .code(let text):
            ScrollView(.horizontal, showsIndicators: false) {
                Text(text).font(.callout.monospaced()).fixedSize()
                    .padding(10)
            }
            .background(.quaternary.opacity(0.5), in: RoundedRectangle(cornerRadius: 6))
        case .table(let rows):
            ScrollView(.horizontal, showsIndicators: false) { table(rows) }
        case .picture(let picture):
            Image(picture.image, scale: 2, label: Text(picture.title))
                .resizable().scaledToFit()
                .frame(maxWidth: CGFloat(picture.image.width) / 2, alignment: .leading)
        case .line:
            Divider()
        }
    }

    private func table(_ rows: [[AttributedString]]) -> some View {
        Grid(alignment: .topLeading, horizontalSpacing: 18, verticalSpacing: 6) {
            ForEach(Array(rows.enumerated()), id: \.offset) { index, row in
                GridRow {
                    ForEach(Array(row.enumerated()), id: \.offset) { _, cell in
                        Text(cell).fontWeight(index == 0 ? .semibold : .regular)
                            .frame(maxWidth: 360, alignment: .leading)
                    }
                }
                if index == 0 { Divider() }
            }
        }
    }
}
