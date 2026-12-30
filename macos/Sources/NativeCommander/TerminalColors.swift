import AppKit
import CNativeCommander

/// Colors as the terminal of the core knows them: 0xRRGGBB.
typealias RGB = UInt32

/// The colors of a terminal, chosen so that each of them can be read on its ground.
enum TerminalColors {
    /// Without a theme, in the order of `Shades.named`.
    private static let onDark: [RGB] = [
        0x2b3032, 0xff6961, 0x5fcf8f, 0xf0c04a, 0x5aa9ff, 0xc792ea, 0x56c8d8, 0xcdd3d1, 0x7a8482, 0xff8a83,
        0x85dfab, 0xf7d57e, 0x8cc4ff, 0xdab4f2, 0x86dbe7, 0xf4f7f6,
    ]
    private static let onLight: [RGB] = [
        0x1c2220, 0xc62f2b, 0x1c7f4f, 0x946200, 0x0a62c8, 0x8a3fb8, 0x0b7a8a, 0x66706d, 0x5a6562, 0xd64540,
        0x24935d, 0xa87200, 0x1f78e0, 0x9f55cc, 0x148c9e, 0x808a87,
    ]

    /// Asks the system, so it has to be called while the appearance of the view is the current one.
    @MainActor
    static func palette(_ look: Look = Look.now, isDark: Bool) -> NcPalette {
        let ground = rgb(look.console)
        let colors = look.theme?.shades(isDark: isDark).named ?? (isDark ? onDark : onLight)
        var palette = NcPalette()
        let named = colors.enumerated().map { index, color in
            // Black on a dark ground is meant as a ground itself. Bright black is what hints are written in.
            index == 0 && isDark ? color : readable(color, on: ground, atLeast: index == 8 ? 3 : 3.8)
        }
        withUnsafeMutableBytes(of: &palette.named) { place in
            named.withUnsafeBytes { place.copyMemory(from: $0) }
        }
        palette.foreground = rgb(look.theme == nil ? .textColor : look.text, on: ground)
        palette.background = ground
        palette.cursor = rgb(look.accent, on: ground)
        return palette
    }

    /// What the color looks like on this ground.
    static func rgb(_ color: NSColor, on ground: RGB = 0) -> RGB {
        guard let color = color.usingColorSpace(.sRGB) else { return ground }
        let parts = [color.redComponent, color.greenComponent, color.blueComponent].map { part in
            RGB((min(max(part, 0), 1) * 255).rounded())
        }
        return mixed(ground, parts[0] << 16 | parts[1] << 8 | parts[2], color.alphaComponent)
    }

    static func mixed(_ one: RGB, _ other: RGB, _ share: CGFloat) -> RGB {
        var result: RGB = 0
        for shift in [16, 8, 0] as [RGB] {
            let (a, b) = (CGFloat(one >> shift & 0xff), CGFloat(other >> shift & 0xff))
            result |= RGB((a + (b - a) * share).rounded()) << shift
        }
        return result
    }

    private static func brightness(_ color: RGB) -> CGFloat {
        func part(_ shift: RGB) -> CGFloat {
            let share = CGFloat(color >> shift & 0xff) / 255
            return share <= 0.04045 ? share / 12.92 : pow((share + 0.055) / 1.055, 2.4)
        }
        return 0.2126 * part(16) + 0.7152 * part(8) + 0.0722 * part(0)
    }

    /// From 1, which cannot be read at all, to 21 for black on white.
    static func contrast(_ one: RGB, _ other: RGB) -> CGFloat {
        let (a, b) = (brightness(one), brightness(other))
        return (max(a, b) + 0.05) / (min(a, b) + 0.05)
    }

    /// The color, moved towards black or white until it can be read. It keeps its character.
    private static func readable(_ color: RGB, on ground: RGB, atLeast least: CGFloat) -> RGB {
        let end: RGB = brightness(ground) < 0.2 ? 0xffffff : 0
        var best = color
        for _ in 0..<40 where contrast(best, ground) < least { best = mixed(best, end, 0.05) }
        return best
    }
}
