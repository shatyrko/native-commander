import AppKit
import CNativeCommander
import CoreText

/// The faces of a font, and which glyph of which font shows a character in the cells of a terminal.
@MainActor
final class TerminalGlyphs {
    /// A character on its place: the font, and where it begins, seen from the left top corner of its cell.
    struct Glyph {
        let font: CTFont
        let number: CGGlyph
        let left: CGFloat
        let base: CGFloat
    }

    private struct Wanted: Hashable {
        let text: UInt32
        let face: Int
        let cells: Int
        let isCentered: Bool
    }

    /// Pixels of the screen in a point.
    let scale: CGFloat
    let cell: CGSize
    /// From the top of a line to the feet of its letters.
    let base: CGFloat
    /// How thick thin lines are.
    let line: CGFloat
    /// Usual, bold, italic, both.
    let faces: [CTFont]
    private var known: [Wanted: Glyph?] = [:]

    init(_ choice: TerminalChoice = TerminalChoice(), scale: CGFloat = 2) {
        self.scale = scale
        let size = CGFloat(min(max(choice.fontSize, 6), 48))
        faces = (0..<4).map { Self.font(choice.font, size, isBold: $0 & 1 != 0, isItalic: $0 & 2 != 0) }
        func aligned(_ length: CGFloat) -> CGFloat { (length * scale).rounded() / scale }
        let usual = faces[0]
        var zero = UniChar(48)
        var glyph = CGGlyph(0)
        CTFontGetGlyphsForCharacters(usual, &zero, &glyph, 1)
        let width = CGFloat(CTFontGetAdvancesForGlyphs(usual, .horizontal, &glyph, nil, 1))
        let (ascent, descent) = (CTFontGetAscent(usual), CTFontGetDescent(usual))
        // A little air between the lines, as in the lists.
        let height = ((ascent + descent) * 1.12 * scale).rounded(.up) / scale
        cell = CGSize(width: max(1 / scale, aligned(width)), height: max(1, height))
        base = aligned(ascent + (height - ascent - descent) / 2)
        line = max(1 / scale, aligned(height / 17))
    }

    private static func font(_ family: String, _ size: CGFloat, isBold: Bool, isItalic: Bool) -> CTFont {
        if !family.isEmpty {
            var traits: NSFontTraitMask = []
            if isBold { traits.insert(.boldFontMask) }
            if isItalic { traits.insert(.italicFontMask) }
            let manager = NSFontManager.shared
            if let font = manager.font(withFamily: family, traits: traits, weight: isBold ? 9 : 5, size: size)
                ?? manager.font(withFamily: family, traits: [], weight: 5, size: size)
            {
                return font as CTFont
            }
        }
        let font = NSFont.monospacedSystemFont(ofSize: size, weight: isBold ? .bold : .regular)
        guard isItalic else { return font as CTFont }
        let look = font.fontDescriptor
        let slanted = look.withSymbolicTraits(look.symbolicTraits.union(.italic))
        return (NSFont(descriptor: slanted, size: size) ?? font) as CTFont
    }

    /// Nothing if no font has this character. `cells`: how much room it has.
    func glyph(_ text: UInt32, face: Int, cells: Int, isCentered: Bool) -> Glyph? {
        let wanted = Wanted(text: text, face: face, cells: cells, isCentered: isCentered)
        if let found = known[wanted] { return found }
        let found = look(for: wanted)
        known[wanted] = found
        return found
    }

    private func look(for wanted: Wanted) -> Glyph? {
        guard let scalar = Unicode.Scalar(wanted.text) else { return nil }
        let text = String(scalar)
        let units = Array(text.utf16)
        var numbers = [CGGlyph](repeating: 0, count: units.count)
        var font = faces[wanted.face]
        CTFontGetGlyphsForCharacters(font, units, &numbers, units.count)
        if numbers[0] == 0 {
            font = CTFontCreateForString(font, text as CFString, CFRange(location: 0, length: units.count))
            CTFontGetGlyphsForCharacters(font, units, &numbers, units.count)
        }
        guard numbers[0] != 0 else { return nil }
        // It must not be larger than its place. Smaller ones stay in the middle of the line.
        let width = CGFloat(CTFontGetAdvancesForGlyphs(font, .horizontal, numbers, nil, 1))
        let room = CGFloat(wanted.cells) * cell.width
        let share = width > room + 0.5 ? room / width : 1
        if share < 1 {
            font = CTFontCreateCopyWithAttributes(font, CTFontGetSize(font) * share, nil, nil)
        }
        let middle = cell.height / 2
        return Glyph(
            font: font, number: numbers[0], left: wanted.isCentered ? (room - width * share) / 2 : 0,
            base: middle + (base - middle) * share)
    }

    // MARK: Colors

    private var colors: [RGB: CGColor] = [:]

    func color(_ rgb: RGB) -> CGColor {
        if let color = colors[rgb] { return color }
        func part(_ shift: RGB) -> CGFloat { CGFloat(rgb >> shift & 0xff) / 255 }
        let color = CGColor(srgbRed: part(16), green: part(8), blue: part(0), alpha: 1)
        // A program that draws a picture with colors needs new ones all the time.
        if colors.count > 4096 { colors = [:] }
        colors[rgb] = color
        return color
    }
}

/// Draws the screen of a terminal. The grounds come first, then the characters, each exactly in its cell.
extension TerminalView {
    /// Characters of one font and one color, which are drawn together.
    private struct Run {
        let font: CTFont
        var glyphs: [CGGlyph] = []
        var places: [CGPoint] = []
    }

    private struct RunKey: Hashable {
        let font: ObjectIdentifier
        let color: RGB
    }

    private static let lines =
        NC_CELL_UNDERLINE | NC_CELL_DOUBLE_UNDERLINE | NC_CELL_CURLY_UNDERLINE | NC_CELL_DOTTED_UNDERLINE
        | NC_CELL_DASHED_UNDERLINE | NC_CELL_STRUCK_OUT

    override func draw(_ dirtyRect: NSRect) {
        guard let context = NSGraphicsContext.current?.cgContext else { return }
        fill(context, dirtyRect.intersection(bounds), cells.isEmpty ? palette.background : screen.background)
        guard columns > 0, cells.count == columns * rows else { return }
        let wanted = (0..<rows).filter { row in
            needsToDraw(
                NSRect(x: 0, y: CGFloat(row) * glyphs.cell.height, width: bounds.width, height: glyphs.cell.height))
        }
        for row in wanted { drawGrounds(context, row) }
        var runs: [RunKey: Run] = [:]
        for row in wanted { drawCharacters(context, row, &runs) }
        draw(runs, context)
        for row in wanted { drawLink(context, row) }
        if wanted.contains(Int(screen.cursor_row)) { drawCursor(context) }
    }

    private func fill(_ context: CGContext, _ place: CGRect, _ color: RGB) {
        context.setFillColor(glyphs.color(color))
        context.fill(place)
    }

    /// To a whole number of the pixels of the screen.
    private func aligned(_ length: CGFloat) -> CGFloat { (length * glyphs.scale).rounded() / glyphs.scale }

    // MARK: Grounds

    /// What is behind a character, with the selection and what a search has found.
    private func ground(of cell: NcCell) -> RGB {
        if cell.has(NC_CELL_FOUND_NOW) { return TerminalColors.mixed(cell.background, warning, 0.75) }
        if cell.has(NC_CELL_SELECTED) {
            return TerminalColors.mixed(cell.background, accent, isDark ? 0.42 : 0.3)
        }
        if cell.has(NC_CELL_FOUND) { return TerminalColors.mixed(cell.background, warning, 0.32) }
        return cell.background
    }

    private func drawGrounds(_ context: CGContext, _ row: Int) {
        func isPlain(_ cell: NcCell) -> Bool {
            cell.has(NC_CELL_PLAIN) && !cell.has(NC_CELL_SELECTED | NC_CELL_FOUND | NC_CELL_FOUND_NOW)
        }
        let start = row * columns
        var column = 0
        while column < columns {
            guard !isPlain(cells[start + column]) else {
                column += 1
                continue
            }
            let (first, color) = (column, ground(of: cells[start + column]))
            repeat { column += 1 } while column < columns && !isPlain(cells[start + column])
                && ground(of: cells[start + column]) == color
            fill(context, cellRect(first, row, cells: column - first), color)
        }
    }

    // MARK: Characters

    private func drawCharacters(_ context: CGContext, _ row: Int, _ runs: inout [RunKey: Run]) {
        for column in 0..<columns {
            let cell = cells[row * columns + column]
            if cell.has(Self.lines) {
                drawLines(context, cellRect(column, row, cells: cell.has(NC_CELL_WIDE) ? 2 : 1), cell)
            }
            guard cell.text != 0, cell.text != 0x20 || cell.has(NC_CELL_JOINED) else { continue }
            if (0x2500...0x259f).contains(cell.text) {
                var shape = NcShape()
                if nc_cell_shape(cell.text, &shape) {
                    draw(shape, context, cellRect(column, row), cell.foreground, on: ground(of: cell))
                    continue
                }
            }
            if cell.has(NC_CELL_JOINED) {
                drawJoined(context, column, row, cell)
                continue
            }
            guard let glyph = glyph(of: cell, column, row) else { continue }
            let key = RunKey(font: ObjectIdentifier(glyph.font), color: cell.foreground)
            let place = cellRect(column, row).origin
            runs[key, default: Run(font: glyph.font)].glyphs.append(glyph.number)
            // Letters are drawn with the first line at the bottom.
            runs[key]?.places.append(CGPoint(x: place.x + glyph.left, y: bounds.height - place.y - glyph.base))
        }
    }

    private func face(of cell: NcCell) -> Int {
        (cell.has(NC_CELL_BOLD) ? 1 : 0) | (cell.has(NC_CELL_ITALIC) ? 2 : 0)
    }

    /// Icons of the fonts for programmers are often wider than a letter, and may use an empty cell behind it.
    private func room(for cell: NcCell, _ column: Int, _ row: Int) -> Int {
        if cell.has(NC_CELL_WIDE) { return 2 }
        let isIcon = (0xe000...0xf8ff).contains(cell.text) || cell.text >= 0xf0000
        let hasRoom = column + 1 < columns && [0, 0x20].contains(cells[row * columns + column + 1].text)
        return isIcon && hasRoom ? 2 : 1
    }

    private func glyph(of cell: NcCell, _ column: Int, _ row: Int) -> TerminalGlyphs.Glyph? {
        glyphs.glyph(
            cell.text, face: face(of: cell), cells: room(for: cell, column, row),
            isCentered: cell.has(NC_CELL_WIDE))
    }

    /// CoreText wants the first line at the bottom, and this view has it at the top.
    private func withLetters(_ context: CGContext, _ draw: () -> Void) {
        context.saveGState()
        context.translateBy(x: 0, y: bounds.height)
        context.scaleBy(x: 1, y: -1)
        context.textMatrix = .identity
        draw()
        context.restoreGState()
    }

    private func draw(_ runs: [RunKey: Run], _ context: CGContext) {
        withLetters(context) {
            for (key, run) in runs {
                context.setFillColor(glyphs.color(key.color))
                CTFontDrawGlyphs(run.font, run.glyphs, run.places, run.glyphs.count, context)
            }
        }
    }

    /// A character of several parts, such as a letter with an accent of its own or a flag.
    private func drawJoined(_ context: CGContext, _ column: Int, _ row: Int, _ cell: NcCell) {
        draw(
            joinedText(column, row), context, cellRect(column, row, cells: room(for: cell, column, row)),
            cell.foreground, font: glyphs.faces[face(of: cell)], isCentered: cell.has(NC_CELL_WIDE))
    }

    /// Any text, made smaller if it does not fit. Returns its width.
    @discardableResult
    private func draw(
        _ text: String, _ context: CGContext, _ place: CGRect, _ color: RGB, font: CTFont, isCentered: Bool = false
    ) -> CGFloat {
        let line = CTLineCreateWithAttributedString(
            NSAttributedString(
                string: text,
                attributes: [
                    .init(kCTFontAttributeName as String): font,
                    .init(kCTForegroundColorAttributeName as String): glyphs.color(color),
                ]))
        let width = CGFloat(CTLineGetTypographicBounds(line, nil, nil, nil))
        let share = width > place.width + 0.5 ? place.width / width : 1
        withLetters(context) {
            context.translateBy(
                x: place.minX + (isCentered ? (place.width - width * share) / 2 : 0),
                y: bounds.height - place.midY)
            context.scaleBy(x: share, y: share)
            context.textPosition = CGPoint(x: 0, y: glyphs.cell.height / 2 - glyphs.base)
            CTLineDraw(line, context)
        }
        return width * share
    }

    // MARK: Lines

    private func lineTop(_ place: CGRect) -> CGFloat {
        aligned(place.minY + min(glyphs.base + 2 * glyphs.line, glyphs.cell.height - glyphs.line))
    }

    private func drawLines(_ context: CGContext, _ place: CGRect, _ cell: NcCell) {
        let (thin, top, color) = (glyphs.line, lineTop(place), cell.underline)
        func line(_ y: CGFloat, _ color: RGB) {
            fill(context, CGRect(x: place.minX, y: y, width: place.width, height: thin), color)
        }
        if cell.has(NC_CELL_UNDERLINE) { line(top, color) }
        if cell.has(NC_CELL_DOUBLE_UNDERLINE) {
            // Between the two at least one pixel of the screen stays free.
            let second = aligned(min(top + 2 * thin, place.maxY - thin))
            line(second, color)
            line(min(top, second - thin - 1 / glyphs.scale), color)
        }
        if cell.has(NC_CELL_DOTTED_UNDERLINE | NC_CELL_DASHED_UNDERLINE) {
            let isDotted = cell.has(NC_CELL_DOTTED_UNDERLINE)
            let part = isDotted ? 2 * thin : glyphs.cell.width / 2
            for x in stride(from: place.minX, to: place.maxX - 0.01, by: isDotted ? part : 2 * part) {
                fill(context, CGRect(x: x, y: top, width: isDotted ? thin : part, height: thin), color)
            }
        }
        if cell.has(NC_CELL_CURLY_UNDERLINE) {
            let high = min(2 * thin, (place.maxY - top) / 2)
            let part = glyphs.cell.width / 2
            let middle = top + high / 2
            let wave = CGMutablePath()
            wave.move(to: CGPoint(x: place.minX, y: middle))
            for x in stride(from: place.minX, to: place.maxX - 0.01, by: 2 * part) {
                wave.addQuadCurve(
                    to: CGPoint(x: x + part, y: middle), control: CGPoint(x: x + part / 2, y: top - high))
                wave.addQuadCurve(
                    to: CGPoint(x: x + 2 * part, y: middle),
                    control: CGPoint(x: x + 1.5 * part, y: top + 2 * high))
            }
            stroke(context, wave, color)
        }
        if cell.has(NC_CELL_STRUCK_OUT) { line(aligned(place.minY + glyphs.base * 0.68), cell.foreground) }
    }

    private func stroke(_ context: CGContext, _ path: CGPath, _ color: RGB) {
        context.setStrokeColor(glyphs.color(color))
        context.setLineWidth(glyphs.line)
        context.setLineCap(.butt)
        context.addPath(path)
        context.strokePath()
    }

    private func drawLink(_ context: CGContext, _ row: Int) {
        guard link.isThere, (link.first.row...max(link.first.row, link.last.row)).contains(row) else { return }
        let first = row == link.first.row ? link.first.column : 0
        let last = row == link.last.row ? link.last.column : columns - 1
        guard last >= first else { return }
        let place = cellRect(first, row, cells: last - first + 1)
        fill(
            context, CGRect(x: place.minX, y: lineTop(place), width: place.width, height: glyphs.line), accent)
    }

    // MARK: Shapes

    /// Lines and blocks that touch those of the next cells. All edges lie on pixels of the screen.
    private func draw(_ shape: NcShape, _ context: CGContext, _ place: CGRect, _ color: RGB, on ground: RGB) {
        if UInt32(shape.kind) == NC_SHAPE_SHADE.rawValue {
            fill(context, place, TerminalColors.mixed(ground, color, CGFloat(shape.shade) / 4))
            return
        }
        if UInt32(shape.kind) == NC_SHAPE_BLOCKS.rawValue {
            let parts = withUnsafeBytes(of: shape.blocks) { $0.map { CGFloat($0) / 8 } }
            for block in [Array(parts[0..<4]), Array(parts[4..<8])] {
                let left = place.minX + aligned(block[0] * place.width)
                let top = place.minY + aligned(block[1] * place.height)
                let right = place.minX + aligned(block[2] * place.width)
                let bottom = place.minY + aligned(block[3] * place.height)
                guard right > left, bottom > top else { continue }
                fill(context, CGRect(x: left, y: top, width: right - left, height: bottom - top), color)
            }
            return
        }
        let arms = [shape.arms.0, shape.arms.1, shape.arms.2, shape.arms.3].map(Int.init)
        // The thin line in the middle, and from it everything else.
        let thin = glyphs.line
        let middle = CGPoint(
            x: place.minX + aligned((place.width - thin) / 2) + thin / 2,
            y: place.minY + aligned((place.height - thin) / 2) + thin / 2)
        if shape.is_round {
            let (up, right) = (arms[0] != 0, arms[1] != 0)
            let radius = min(place.width, place.height) / 2
            let path = CGMutablePath()
            path.move(to: CGPoint(x: middle.x, y: up ? place.minY : place.maxY))
            path.addLine(to: CGPoint(x: middle.x, y: middle.y + (up ? -radius : radius)))
            path.addQuadCurve(to: CGPoint(x: middle.x + (right ? radius : -radius), y: middle.y), control: middle)
            path.addLine(to: CGPoint(x: right ? place.maxX : place.minX, y: middle.y))
            stroke(context, path, color)
            return
        }
        drawFrame(context, place, middle, arms, color, on: ground)
    }

    /// Lines from the middle to the edges: 0 none, 1 thin, 2 thick, 3 double.
    private func drawFrame(
        _ context: CGContext, _ place: CGRect, _ middle: CGPoint, _ arms: [Int], _ color: RGB, on ground: RGB
    ) {
        let (thin, double) = (glyphs.line, 3)
        func half(_ weight: Int) -> CGFloat { weight == 0 ? 0 : weight == 1 ? thin / 2 : 1.5 * thin }
        /// A bar from near the middle to the edge at this side. `from` is measured away from the middle.
        func bar(_ side: Int, _ from: CGFloat, _ half: CGFloat, _ color: RGB) {
            let isUpright = side % 2 == 0
            let isForward = side == 1 || side == 2
            let edge = [place.minY, place.maxX, place.maxY, place.minX][side]
            let start = (isUpright ? middle.y : middle.x) + (isForward ? from : -from)
            let (low, length) = (min(start, edge), abs(edge - start))
            fill(
                context,
                isUpright
                    ? CGRect(x: middle.x - half, y: low, width: 2 * half, height: length)
                    : CGRect(x: low, y: middle.y - half, width: length, height: 2 * half), color)
        }
        func across(_ side: Int) -> (Int, Int) { (arms[(side + 1) % 4], arms[(side + 3) % 4]) }
        for side in 0..<4 where arms[side] != 0 && arms[side] != double {
            let (one, other) = across(side)
            // At a double line that goes on, a single one begins behind it.
            let ends = one == double && other == double && arms[(side + 2) % 4] == 0
            bar(side, ends ? thin / 2 : -max(half(one), half(other)), half(arms[side]), color)
        }
        for side in 0..<4 where arms[side] == double {
            let (one, other) = across(side)
            bar(side, -max(half(one), half(other)), 1.5 * thin, color)
        }
        for side in 0..<4 where arms[side] == double {
            let (one, other) = across(side)
            let isCrossed =
                one != double && other != double && (one != 0 || other != 0)
                && (arms[(side + 2) % 4] == 0 || (one != 0 && other != 0))
            bar(side, isCrossed ? thin / 2 : -thin / 2, thin / 2, ground)
        }
    }

    // MARK: The cursor

    private func drawCursor(_ context: CGContext) {
        let (column, row) = (Int(screen.cursor_column), Int(screen.cursor_row))
        guard column < columns, row < rows else { return }
        if !marked.isEmpty {
            drawMarked(context, column, row)
            return
        }
        guard UInt32(screen.cursor) != NC_CURSOR_HIDDEN.rawValue else { return }
        let (color, thin) = (screen.cursor_color, glyphs.line)
        let cell = cells[row * columns + column]
        let place = cellRect(column, row, cells: cell.has(NC_CELL_WIDE) ? 2 : 1)
        if !isFocused {
            // Only where it is. The keys go somewhere else.
            context.setStrokeColor(glyphs.color(color))
            context.stroke(place.insetBy(dx: thin / 2, dy: thin / 2), width: thin)
            return
        }
        switch UInt32(screen.cursor) {
        case NC_CURSOR_BAR.rawValue:
            fill(context, CGRect(x: place.minX, y: place.minY, width: 2 * thin, height: place.height), color)
        case NC_CURSOR_UNDERLINE.rawValue:
            fill(
                context, CGRect(x: place.minX, y: place.maxY - 2 * thin, width: place.width, height: 2 * thin),
                color)
        default:
            fill(context, place, color)
            // The character once more, in a color that can be read on the cursor.
            let (dark, light): (RGB, RGB) = (0x101214, 0xffffff)
            let ink =
                TerminalColors.contrast(color, dark) > TerminalColors.contrast(color, light) ? dark : light
            let text =
                cell.has(NC_CELL_JOINED)
                ? joinedText(column, row) : Unicode.Scalar(cell.text).map { String($0) } ?? ""
            guard cell.text != 0, !text.isEmpty else { return }
            context.saveGState()
            context.clip(to: place)
            draw(
                text, context, place, ink, font: glyphs.faces[face(of: cell)], isCentered: cell.has(NC_CELL_WIDE))
            context.restoreGState()
        }
    }

    /// What is being composed, until it is finished.
    private func drawMarked(_ context: CGContext, _ column: Int, _ row: Int) {
        let place = cellRect(column, row)
        let font = glyphs.faces[0]
        let width = (marked as NSString).size(withAttributes: [.font: font as NSFont]).width
        let room = CGRect(x: place.minX, y: place.minY, width: width + 1, height: place.height)
        fill(context, room, screen.background)
        draw(marked, context, room, palette.foreground, font: font)
        fill(
            context, CGRect(x: room.minX, y: room.maxY - glyphs.line, width: width, height: glyphs.line),
            screen.cursor_color)
    }
}
