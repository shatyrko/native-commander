import AppKit
import CNativeCommander
import PDFKit
import Vision

/// Printed pages: what PDFKit knows about the letters in a PDF file, and what macOS recognizes in pictures of
/// them.
enum Printed {
    /// Letters that stand beside each other and look the same.
    struct Piece {
        var text: String
        var link = ""
        /// From the top left corner of the page.
        var box: CGRect
        /// Of the font; 0 if only the height is known.
        var size: CGFloat = 0
        var look: UInt32 = 0
    }

    struct Sheet {
        let height: CGFloat
        let pieces: [Piece]
    }

    /// Of a long document somebody sees only the beginning at first.
    private static let pagesForALook = 20
    /// Dots for each point of the page. Vision needs no more.
    private static let sharpness: CGFloat = 200.0 / 72
    /// The longer side of a picture, in dots.
    private static let largest: CGFloat = 4000

    /// Takes long.
    static func read(
        _ path: String, whole: Bool, _ goOn: Archives.GoOn, _ tell: FileWork.Tell
    ) throws(Documents.Failure) -> Documents.Document {
        guard let pdf = PDFDocument(url: URL(fileURLWithPath: path)) else {
            throw Documents.Failure(NC_ERROR_DAMAGED)
        }
        if pdf.isLocked, !pdf.unlock(withPassword: "") { throw Documents.Failure(NC_ERROR_LOCKED) }
        let count = whole ? pdf.pageCount : min(pdf.pageCount, pagesForALook)
        var sheets: [Sheet] = []
        for index in 0..<count {
            guard goOn.goesOn else { throw Documents.Failure(NC_ERROR_STOPPED) }
            tell(index, count)
            autoreleasepool {
                guard let page = pdf.page(at: index) else { return }
                let size = shownSize(of: page)
                var pieces = letters(of: page, size)
                // Its letters are only a picture, or there are none.
                if pieces.isEmpty, whole, let picture = draw(page, size) { pieces = recognize(picture, size) }
                sheets.append(Sheet(height: size.height, pieces: pieces))
            }
        }
        return try document(sheets)
    }

    static func readPicture(_ path: String) throws(Documents.Failure) -> Documents.Document {
        guard let picture = picture(at: path) else { throw Documents.Failure(NC_ERROR_DAMAGED) }
        let size = CGSize(width: picture.width, height: picture.height)
        return try document([Sheet(height: size.height, pieces: recognize(picture, size))])
    }

    private static func document(_ sheets: [Sheet]) throws(Documents.Failure) -> Documents.Document {
        if sheets.allSatisfy(\.pieces.isEmpty) { throw Documents.Failure(NC_ERROR_NO_TEXT) }
        return try Documents.document(of: sheets)
    }

    // MARK: The letters of a PDF

    /// As somebody sees it, in points.
    private static func shownSize(of page: PDFPage) -> CGSize {
        let size = page.bounds(for: .cropBox).size
        return page.rotation % 180 == 0 ? size : CGSize(width: size.height, height: size.width)
    }

    private struct Look: Equatable {
        var size: CGFloat = 0
        var bits: UInt32 = 0

        init(_ font: NSFont?) {
            guard let font else { return }
            size = font.pointSize
            let (traits, name) = (font.fontDescriptor.symbolicTraits, font.fontName.lowercased())
            let has = { (words: [String]) in words.contains { name.contains($0) } }
            if traits.contains(.bold) || has(["bold", "black", "heavy", "demi"]) {
                bits |= UInt32(NC_PIECE_BOLD)
            }
            if traits.contains(.italic) || has(["italic", "oblique", "slanted"]) {
                bits |= UInt32(NC_PIECE_ITALIC)
            }
            if traits.contains(.monoSpace) || has(["mono", "courier", "consolas", "menlo", "monaco"]) {
                bits |= UInt32(NC_PIECE_CODE)
            }
        }
    }

    private static func letters(of page: PDFPage, _ size: CGSize) -> [Piece] {
        guard let text = page.attributedString, text.length > 0 else { return [] }
        // The page may be turned, and its visible part may begin anywhere.
        let place = page.transform(for: .cropBox)
        let shown = { (box: CGRect) in
            let box = box.applying(place)
            return CGRect(x: box.minX, y: size.height - box.maxY, width: box.width, height: box.height)
        }
        let links = page.annotations.compactMap { note -> (CGRect, String)? in
            guard note.type == "Link", let url = note.url ?? (note.action as? PDFActionURL)?.url else {
                return nil
            }
            return (shown(note.bounds), url.absoluteString)
        }
        var pieces: [Piece] = []
        let letters = text.string as NSString
        text.enumerateAttribute(.font, in: NSRange(location: 0, length: text.length)) { font, range, _ in
            let look = Look(font as? NSFont)
            var before: Piece?
            for word in words(of: letters, in: range) {
                guard let box = page.selection(for: word)?.bounds(for: page), !box.isEmpty else { continue }
                var piece = Piece(text: letters.substring(with: word), box: shown(box), look: look.bits)
                // Some files draw letters of one point and make them larger.
                let height = piece.box.height
                if look.size > height * 0.5, look.size < height * 1.4 { piece.size = look.size }
                let middle = CGPoint(x: piece.box.midX, y: piece.box.midY)
                piece.link = links.first { $0.0.contains(middle) }?.1 ?? ""
                if let last = before, let both = joined(last, piece) {
                    before = both
                } else {
                    if let before { pieces.append(before) }
                    before = piece
                }
            }
            if let before { pieces.append(before) }
        }
        return pieces
    }

    private static func words(of text: NSString, in range: NSRange) -> [NSRange] {
        let isSpace = { (at: Int) in
            Unicode.Scalar(text.character(at: at)).map(CharacterSet.whitespacesAndNewlines.contains) ?? false
        }
        var (words, start): ([NSRange], Int) = ([], range.location)
        let end = NSMaxRange(range)
        while start < end {
            var stop = start
            while stop < end, !isSpace(stop) { stop += 1 }
            if stop > start { words.append(NSRange(location: start, length: stop - start)) }
            start = stop + 1
        }
        return words
    }

    /// Two words of one line, unless there is so much between them that they belong to different columns.
    private static func joined(_ one: Piece, _ other: Piece) -> Piece? {
        let gap = other.box.minX - one.box.maxX
        let height = max(one.box.height, other.box.height)
        guard one.link == other.link, one.size == other.size, abs(one.box.midY - other.box.midY) < height * 0.3,
            gap > -height * 0.2, gap < height * 0.8
        else { return nil }
        var both = one
        both.text += " " + other.text
        both.box = one.box.union(other.box)
        return both
    }

    // MARK: Letters in pictures

    private static func draw(_ page: PDFPage, _ size: CGSize) -> CGImage? {
        guard size.width > 0, size.height > 0 else { return nil }
        let scale = min(sharpness, largest / max(size.width, size.height))
        let (width, height) = (Int(size.width * scale), Int(size.height * scale))
        guard width > 0, height > 0,
            let context = CGContext(
                data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0,
                space: CGColorSpaceCreateDeviceGray(), bitmapInfo: CGImageAlphaInfo.none.rawValue)
        else { return nil }
        context.setFillColor(gray: 1, alpha: 1)
        context.fill(CGRect(x: 0, y: 0, width: width, height: height))
        context.scaleBy(x: scale, y: scale)
        page.draw(with: .cropBox, to: context)
        return context.makeImage()
    }

    private static func picture(at path: String) -> CGImage? {
        guard let source = CGImageSourceCreateWithURL(URL(fileURLWithPath: path) as CFURL, nil) else {
            return nil
        }
        // A photograph can lie on its side.
        let options: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceThumbnailMaxPixelSize: largest,
        ]
        return CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary)
    }

    /// macOS finds out by itself in which languages it is written.
    private static func recognize(_ picture: CGImage, _ size: CGSize) -> [Piece] {
        let request = VNRecognizeTextRequest()
        request.recognitionLevel = .accurate
        request.usesLanguageCorrection = true
        request.automaticallyDetectsLanguage = true
        // Those of the person are the most likely ones.
        let known = (try? request.supportedRecognitionLanguages()) ?? []
        let mine = Locale.preferredLanguages.compactMap { language in
            let code = Locale(identifier: language).language.languageCode
            return known.first { Locale(identifier: $0).language.languageCode == code }
        }
        if !mine.isEmpty { request.recognitionLanguages = mine }
        try? VNImageRequestHandler(cgImage: picture, options: [:]).perform([request])
        return (request.results ?? []).compactMap { line in
            // It is quite unsure about dirt on the paper.
            guard let best = line.topCandidates(1).first, best.confidence > 0.2 else { return nil }
            let box = line.boundingBox
            return Piece(
                text: best.string,
                box: CGRect(
                    x: box.minX * size.width, y: (1 - box.maxY) * size.height, width: box.width * size.width,
                    height: box.height * size.height))
        }
    }
}
