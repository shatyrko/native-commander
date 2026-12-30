import AppKit
import Observation

/// The colors of the window. Without a theme all of them come from macOS.
@MainActor
struct Look {
    let theme: Theme?

    /// Behind the panes.
    var window = NSColor.windowBackgroundColor
    /// Beside the panes. Nothing leaves it to the material of macOS.
    var side: NSColor?
    /// Of a pane.
    var ground = NSColor.controlBackgroundColor
    /// Of the terminal.
    var console = NSColor.controlBackgroundColor
    /// The tab in front. Nothing is what macOS would take.
    var raised: NSColor?
    var text = NSColor.labelColor
    var second = NSColor.secondaryLabelColor
    var quiet = NSColor.tertiaryLabelColor
    var line = NSColor.separatorColor
    var fill = NSColor.quaternarySystemFill
    var strongFill = NSColor.tertiarySystemFill
    var stripe: NSColor?
    var accent = NSColor.controlAccentColor
    /// Of the rows, in the list that has the keys and in the others.
    var selection = NSColor.selectedContentBackgroundColor
    var restingSelection = NSColor.unemphasizedSelectedContentBackgroundColor
    var onSelection = NSColor.alternateSelectedControlTextColor

    init(theme: Theme? = nil, isAccentOfSystem: Bool = false) {
        self.theme = theme
        guard let theme else { return }
        func color(_ make: @escaping @Sendable (Shades, Bool) -> NSColor) -> NSColor {
            Self.color(of: theme, make)
        }
        window = color { shades, _ in NSColor(rgb: shades.window) }
        side = color { shades, _ in NSColor(rgb: shades.side) }
        ground = color { shades, _ in NSColor(rgb: shades.pane) }
        console = color { shades, _ in NSColor(rgb: shades.side) }
        raised = color { shades, isDark in
            NSColor(rgb: TerminalColors.mixed(shades.pane, 0xffffff, isDark ? 0.12 : 0.7))
        }
        text = color { NSColor(rgb: $0.text, $1 ? 0.94 : 0.92) }
        second = color { NSColor(rgb: $0.text, $1 ? 0.64 : 0.68) }
        quiet = color { NSColor(rgb: $0.text, $1 ? 0.40 : 0.48) }
        line = color { shades, _ in NSColor(rgb: shades.text, 0.14) }
        fill = color { shades, _ in NSColor(rgb: shades.text, 0.07) }
        strongFill = color { shades, _ in NSColor(rgb: shades.text, 0.13) }
        stripe = color { shades, _ in NSColor(rgb: shades.text, 0.03) }
        restingSelection = color { shades, _ in NSColor(rgb: shades.text, 0.13) }
        onSelection = color { shades, _ in NSColor(rgb: shades.text) }
        if !isAccentOfSystem { accent = color { shades, _ in NSColor(rgb: shades.accent) } }
        // Not the full color: a name has to be easy to read on it.
        selection = color { shades, isDark in
            let accent =
                isAccentOfSystem ? TerminalColors.rgb(.controlAccentColor) : shades.accent
            return NSColor(rgb: TerminalColors.mixed(shades.pane, accent, isDark ? 0.36 : 0.24))
        }
    }

    /// One that follows the appearance. AppKit may ask for it on any thread.
    private nonisolated static func color(
        of theme: Theme, _ make: @escaping @Sendable (Shades, Bool) -> NSColor
    ) -> NSColor {
        NSColor(name: nil) { appearance in
            let isDark = appearance.isDark
            return make(theme.shades(isDark: isDark), isDark)
        }
    }

    static var now: Look { Looks.shared.now }
}

/// The one look that everything has. Views of SwiftUI follow it by themselves, and the window tells the others.
@MainActor @Observable
final class Looks {
    static let shared = Looks()

    private(set) var now = Look()
    @ObservationIgnored private var choice = ("", false)

    /// True if the colors are others now.
    @discardableResult
    func use(_ settings: Settings) -> Bool {
        let theme = Theme.named(settings.theme)
        let choice = (theme?.name ?? "", theme != nil && settings.accentOfSystem)
        guard choice != self.choice else { return false }
        self.choice = choice
        now = Look(theme: theme, isAccentOfSystem: choice.1)
        return true
    }
}

extension NSAppearance {
    var isDark: Bool {
        bestMatch(from: [.aqua, .darkAqua, .accessibilityHighContrastAqua, .accessibilityHighContrastDarkAqua])
            .map { $0 == .darkAqua || $0 == .accessibilityHighContrastDarkAqua } ?? false
    }
}

extension NSColor {
    convenience init(rgb: RGB, _ alpha: CGFloat = 1) {
        func part(_ shift: RGB) -> CGFloat { CGFloat(rgb >> shift & 0xff) / 255 }
        self.init(srgbRed: part(16), green: part(8), blue: part(0), alpha: alpha)
    }
}

/// The titles of the columns in the colors of a theme. Without one macOS draws them.
@MainActor
final class ThemedHeader: NSTableHeaderView {
    override func draw(_ dirtyRect: NSRect) {
        guard let tableView else { return }
        let look = Look.now
        look.ground.setFill()
        dirtyRect.fill()
        look.line.setFill()
        NSRect(x: dirtyRect.minX, y: bounds.maxY - 1, width: dirtyRect.width, height: 1).fill()
        let sorting = tableView.sortDescriptors.first
        let font = NSFont.systemFont(ofSize: 11, weight: .medium)
        for (index, column) in tableView.tableColumns.enumerated() where !column.isHidden {
            let place = headerRect(ofColumn: index)
            guard place.intersects(dirtyRect) else { continue }
            look.line.setFill()
            NSRect(x: place.maxX - 1, y: place.minY + 5, width: 1, height: place.height - 10).fill()
            let isSorted = sorting != nil && sorting?.key == column.sortDescriptorPrototype?.key
            var room = place.insetBy(dx: 6, dy: 0)
            if isSorted {
                let isRight = column.headerCell.alignment == .right
                drawArrow(
                    isUp: sorting?.ascending == true,
                    at: NSPoint(x: isRight ? room.minX + 4 : room.maxX - 6, y: room.midY), look.second)
                room.size.width -= 14
                if isRight { room.origin.x += 14 }
            }
            let style = NSMutableParagraphStyle()
            style.alignment = column.headerCell.alignment
            style.lineBreakMode = .byTruncatingTail
            let title = column.title as NSString
            let height = title.size(withAttributes: [.font: font]).height
            room.origin.y = (place.midY - height / 2).rounded()
            room.size.height = height
            title.draw(
                in: room,
                withAttributes: [
                    .font: font, .paragraphStyle: style, .foregroundColor: isSorted ? look.text : look.second,
                ])
        }
    }

    private func drawArrow(isUp: Bool, at middle: NSPoint, _ color: NSColor) {
        // The view is flipped, so up is less.
        let tip: CGFloat = isUp ? -1.75 : 1.75
        let path = NSBezierPath()
        path.move(to: NSPoint(x: middle.x - 3.5, y: middle.y - tip))
        path.line(to: NSPoint(x: middle.x, y: middle.y + tip))
        path.line(to: NSPoint(x: middle.x + 3.5, y: middle.y - tip))
        path.lineWidth = 1.5
        path.lineCapStyle = .round
        path.lineJoinStyle = .round
        color.setStroke()
        path.stroke()
    }
}
