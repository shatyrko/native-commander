import AppKit
import CNativeCommander
import PDFKit

/// Is asked by the core again and again while it makes a file.
private func makingGoesOn(_ context: UnsafeMutableRawPointer?) -> Bool {
    guard let context else { return true }
    return Unmanaged<Archives.GoOn>.fromOpaque(context).takeUnretainedValue().goesOn
}

/// A PDF file whose pages can be taken. It does not change, so many threads may use it at once.
final class PdfFile: @unchecked Sendable {
    struct Problem: Error {
        let code: UInt32
        /// For people.
        let message: String

        var needsPassword: Bool {
            code == NC_ERROR_LOCKED.rawValue || code == NC_ERROR_WRONG_PASSWORD.rawValue
        }

        fileprivate init(_ error: NcError) {
            code = error.code
            message =
                switch error.code {
                case NC_ERROR_LOCKED.rawValue: "It needs a password."
                case NC_ERROR_WRONG_PASSWORD.rawValue: "The password is wrong."
                case NC_ERROR_DAMAGED.rawValue: "The file is damaged, or it is no PDF."
                case NC_ERROR_TOO_LARGE.rawValue: "The file is larger than 1 GB."
                case NC_ERROR_NOT_FOUND.rawValue: "The file is not there any more."
                case NC_ERROR_PERMISSION_DENIED.rawValue: "You may not read this file."
                default: error.text
                }
        }
        init(_ message: String) { (code, self.message) = (NC_ERROR_OTHER.rawValue, message) }
        fileprivate init(_ failure: Archives.Failure) { (code, message) = (failure.code, failure.message) }
    }

    /// Bytes of a file in an archive.
    private static let mostUnpacked: UInt64 = 1 << 30

    let path: String
    /// Where its contents are; somewhere else if it is in an archive.
    let place: String
    let password: String
    let pageCount: Int
    /// It has a password, or does not want to be printed or changed.
    let isLocked: Bool
    /// Bytes.
    let size: Int
    /// Nothing if it is a light one.
    private let raw: OpaquePointer?
    private let isCopy: Bool

    /// Reads all of it, also out of an archive. Takes long.
    init(_ path: String, password: String = "") throws(Problem) {
        var place = path
        if Archives.isInside(path) {
            do {
                place = try Archives.takeOutForMyself(path, atMost: Self.mostUnpacked)
            } catch {
                guard let failure = error as? Archives.Failure else { throw Problem(NcError()) }
                throw Problem(failure)
            }
        }
        let (bytes, secret) = (Array(place.utf8), Array(password.utf8))
        var error = NcError()
        guard let raw = nc_pdf_open(bytes, bytes.count, secret, secret.count, &error) else {
            if place != path { unlink(place) }
            throw Problem(error)
        }
        (self.path, self.place, self.password, self.raw) = (path, place, password, raw)
        (pageCount, isLocked, isCopy) = (nc_pdf_page_count(raw), nc_pdf_is_locked(raw), place != path)
        size = Self.size(of: place)
    }

    /// The same without its contents, which can be large. Whoever needs them opens it again.
    private init(light other: PdfFile) {
        (path, place, password) = (other.path, other.path, other.password)
        (pageCount, isLocked, size) = (other.pageCount, other.isLocked, other.size)
        (raw, isCopy) = (nil, false)
    }

    deinit {
        if let raw { nc_pdf_free(raw) }
        if isCopy { unlink(place) }
    }

    var light: PdfFile { PdfFile(light: self) }

    /// With its contents.
    func whole() throws(Problem) -> PdfFile { raw == nil ? try PdfFile(path, password: password) : self }

    private static func size(of path: String) -> Int {
        var facts = stat()
        return stat(path, &facts) == 0 ? Int(facts.st_size) : 0
    }

    // MARK: New files

    /// One page of a new file. The first file and the first page are 0.
    struct Page: Equatable, Sendable {
        var file = 0
        var page = 0
        /// Quarters to the right.
        var turns = 0
    }

    /// The contents of a new file. Nothing if somebody has stopped it. Takes long.
    static func make(_ files: [PdfFile], _ pages: [Page], _ goOn: Archives.GoOn) throws(Problem) -> Data {
        let sources = files.map(\.raw)
        let takes = pages.map {
            NcTake(source: UInt32($0.file), page: UInt32($0.page), turns: UInt32($0.turns & 3))
        }
        var error = NcError()
        let made = withExtendedLifetime((files, goOn)) {
            nc_pdf_assemble(
                sources, sources.count, takes, takes.count, makingGoesOn,
                Unmanaged.passUnretained(goOn).toOpaque(), &error)
        }
        return try taken(made, error)
    }

    /// How fine the pictures of a smaller file are.
    struct Fineness: Equatable, Sendable {
        /// For each inch of paper.
        let dots: Int
        /// Of photographs, from 1 to 100.
        let quality: Int
    }

    /// A smaller file, and where its largest new picture is.
    struct Shrunk: Sendable {
        /// Nothing if somebody has stopped it.
        let contents: Data
        /// So many have changed.
        let pictures: Int
        fileprivate let page: Int
        /// As a part of the page, from its top left corner.
        fileprivate let place: CGRect
    }

    /// The same pages in fewer bytes. Letters, lines and links stay as they are. Takes long.
    func shrunk(_ fineness: Fineness, _ goOn: Archives.GoOn) throws(Problem) -> Shrunk {
        var (error, facts) = (NcError(), NcShrunk())
        let made = withExtendedLifetime((self, goOn)) {
            nc_pdf_shrink(
                raw, UInt32(fineness.dots), UInt32(fineness.quality), &facts, makingGoesOn,
                Unmanaged.passUnretained(goOn).toOpaque(), &error)
        }
        return Shrunk(
            contents: try Self.taken(made, error), pictures: Int(facts.pictures), page: Int(facts.page),
            place: CGRect(
                x: CGFloat(facts.left), y: CGFloat(facts.top), width: CGFloat(facts.width),
                height: CGFloat(facts.height)))
    }

    private static func taken(_ made: NcBytes, _ error: NcError) throws(Problem) -> Data {
        defer { nc_bytes_free(made) }
        if error.code != NC_OK.rawValue, error.code != NC_ERROR_STOPPED.rawValue { throw Problem(error) }
        return made.data.map { Data(bytes: $0, count: made.length) } ?? Data()
    }

    // MARK: Before and after

    /// A picture is never changed after it was made.
    struct Pieces: @unchecked Sendable {
        let before: CGImage
        let after: CGImage
    }

    /// The same piece of the largest picture from the old and from the new file, where most is to be seen.
    func beforeAndAfter(_ made: Shrunk, width: Int, height: Int, perInch: CGFloat) -> Pieces? {
        guard let old = PDFDocument(url: URL(fileURLWithPath: place)),
            !old.isLocked || old.unlock(withPassword: password), let new = PDFDocument(data: made.contents),
            let (page, other) = old.page(at: made.page).flatMap({ one in
                new.page(at: made.page).map { (one, $0) }
            })
        else { return nil }
        let (size, piece) = (page.shownSize, CGSize(width: width, height: height))
        let scale = perInch / 72
        let whole = CGSize(width: size.width * scale, height: size.height * scale)
        // Looking for the place in a small picture is quick.
        let part = min(1, 600 / max(whole.width, whole.height, 1))
        let small = CGSize(width: whole.width * part, height: whole.height * part)
        let inside = CGRect(
            x: made.place.minX * small.width, y: made.place.minY * small.height,
            width: made.place.width * small.width, height: made.place.height * small.height)
        guard let gray = page.drawn(scale: scale * part, CGRect(origin: .zero, size: small), isGray: true)
        else { return nil }
        let best = Self.liveliest(
            gray, inside, CGSize(width: piece.width * part, height: piece.height * part))
        let corner = CGPoint(
            x: max(0, min(best.x / part, whole.width - piece.width)).rounded(),
            y: max(0, min(best.y / part, whole.height - piece.height)).rounded())
        let area = CGRect(origin: corner, size: piece)
        guard let before = page.drawn(scale: scale, area), let after = other.drawn(scale: scale, area) else {
            return nil
        }
        return Pieces(before: before, after: after)
    }

    /// The place of this size in a gray picture in which neighbours differ most.
    private static func liveliest(_ picture: CGImage, _ inside: CGRect, _ size: CGSize) -> CGPoint {
        guard let data = picture.dataProvider?.data as Data? else { return inside.origin }
        let (width, height, line) = (picture.width, picture.height, picture.bytesPerRow)
        // The sum of all differences above and to the left of each dot.
        var sums = [Int](repeating: 0, count: (width + 1) * (height + 1))
        data.withUnsafeBytes { dots in
            for y in 0..<height {
                for x in 0..<width {
                    let here = Int(dots[y * line + x])
                    let right = Int(dots[y * line + min(x + 1, width - 1)])
                    let below = Int(dots[min(y + 1, height - 1) * line + x])
                    let at = (y + 1) * (width + 1) + x + 1
                    sums[at] =
                        sums[at - 1] + sums[at - width - 1] - sums[at - width - 2] + abs(here - right)
                        + abs(here - below)
                }
            }
        }
        let (across, down) = (max(1, Int(size.width)), max(1, Int(size.height)))
        let step = max(1, min(across, down) / 6)
        let (left, top) = (max(0, Int(inside.minX)), max(0, Int(inside.minY)))
        var (best, most) = (CGPoint(x: left, y: top), -1)
        for y in stride(from: top, through: max(top, Int(inside.maxY) - down), by: step) {
            for x in stride(from: left, through: max(left, Int(inside.maxX) - across), by: step) {
                let (right, bottom) = (min(x + across, width), min(y + down, height))
                guard x < right, y < bottom else { continue }
                let row = width + 1
                let sum =
                    sums[bottom * row + right] - sums[bottom * row + x] - sums[y * row + right]
                    + sums[y * row + x]
                if sum > most { (best, most) = (CGPoint(x: x, y: y), sum) }
            }
        }
        return best
    }

    // MARK: Pages as a text

    /// The pages that somebody means by "1-3, 7, 10-", counted from 0, each of them once and in this order.
    /// "5-2" goes backwards. Nothing if it cannot be understood or there are no such pages.
    static func pages(in text: String, of count: Int) -> [Int]? {
        // People also write a long dash.
        var plain = text.replacingOccurrences(of: "–", with: "-").replacingOccurrences(of: ";", with: ",")
        // "1 3 5" as well as "1 - 3".
        while let wide = plain.range(of: " -") ?? plain.range(of: "- ") {
            plain.replaceSubrange(wide, with: "-")
        }
        var (pages, known): ([Int], Set<Int>) = ([], [])
        for word in plain.split(whereSeparator: { $0 == "," || $0.isWhitespace }) {
            let ends = word.split(separator: "-", omittingEmptySubsequences: false).map(String.init)
            let isNumber = { (end: String) in end.isEmpty || end.allSatisfy { $0.isASCII && $0.isNumber } }
            guard ends.count <= 2, ends.allSatisfy(isNumber), !ends.allSatisfy(\.isEmpty) else { return nil }
            // One that is too long for a number is no page either.
            let first = ends[0].isEmpty ? 1 : Int(ends[0]) ?? 0
            let last = ends.count == 1 ? first : ends[1].isEmpty ? count : Int(ends[1]) ?? 0
            guard (1...max(1, count)).contains(first), (1...max(1, count)).contains(last), count > 0 else {
                return nil
            }
            for page in stride(from: first, through: last, by: first <= last ? 1 : -1)
            where known.insert(page).inserted {
                pages.append(page - 1)
            }
        }
        return pages
    }

    /// The same the other way round.
    static func text(of pages: [Int]) -> String {
        var (parts, start): ([String], Int) = ([], 0)
        while start < pages.count {
            var end = start + 1
            let step = end < pages.count && pages[end] == pages[start] - 1 ? -1 : 1
            while end < pages.count, pages[end] == pages[end - 1] + step { end += 1 }
            if end - start > 2 || (end - start == 2 && step > 0) {
                parts.append("\(pages[start] + 1)-\(pages[end - 1] + 1)")
            } else {
                parts += pages[start..<end].map { String($0 + 1) }
            }
            start = end
        }
        return parts.joined(separator: ", ")
    }
}

extension PDFPage {
    /// As somebody sees it, in points.
    var shownSize: CGSize {
        let size = bounds(for: .cropBox).size
        return rotation % 180 == 0 ? size : CGSize(width: size.height, height: size.width)
    }

    /// A part of the page on white paper. `area` is in dots from the top left corner.
    func drawn(scale: CGFloat, _ area: CGRect, isGray: Bool = false) -> CGImage? {
        let (width, height) = (Int(area.width.rounded()), Int(area.height.rounded()))
        guard width > 0, height > 0,
            let space = isGray ? CGColorSpaceCreateDeviceGray() : CGColorSpace(name: CGColorSpace.sRGB),
            let context = CGContext(
                data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0, space: space,
                bitmapInfo: (isGray ? CGImageAlphaInfo.none : .noneSkipLast).rawValue)
        else { return nil }
        context.setFillColor(CGColor(gray: 1, alpha: 1))
        context.fill(CGRect(x: 0, y: 0, width: width, height: height))
        context.translateBy(x: -area.minX, y: -(shownSize.height * scale - area.maxY))
        context.scaleBy(x: scale, y: scale)
        draw(with: .cropBox, to: context)
        return context.makeImage()
    }
}

/// Draws pages one after the other, away from the window.
actor PagePainter {
    /// A picture is never changed after it was made.
    struct Drawn: @unchecked Sendable {
        let image: CGImage
    }

    private let files: [PdfFile]
    private var open: [Int: PDFDocument] = [:]

    init(_ files: [PdfFile]) { self.files = files }

    /// `side` is the longer one, in dots.
    func draw(_ file: Int, _ page: Int, side: CGFloat) -> Drawn? {
        // Whoever has scrolled on does not need it any more.
        guard !Task.isCancelled, let page = document(file)?.page(at: page) else { return nil }
        let size = page.shownSize
        let scale = side / max(size.width, size.height, 1)
        let area = CGRect(
            x: 0, y: 0, width: max(1, size.width * scale), height: max(1, size.height * scale))
        return autoreleasepool { page.drawn(scale: scale, area).map(Drawn.init) }
    }

    private func document(_ file: Int) -> PDFDocument? {
        if let known = open[file] { return known }
        guard let document = PDFDocument(url: URL(fileURLWithPath: files[file].place)) else { return nil }
        if document.isLocked { document.unlock(withPassword: files[file].password) }
        open[file] = document
        return document
    }
}
