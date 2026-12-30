import SwiftUI

/// Small pictures of all themes, with the look of macOS first.
struct ThemeTiles: View {
    @Binding var chosen: String
    @Environment(\.colorScheme) private var scheme

    private static let columns = Array(repeating: SwiftUI.GridItem(.flexible(), spacing: 10), count: 5)

    var body: some View {
        LazyVGrid(columns: Self.columns, spacing: 10) {
            tile(nil)
            ForEach(Theme.all, id: \.name) { tile($0) }
        }
        .padding(.vertical, 4)
    }

    private func tile(_ theme: Theme?) -> some View {
        let name = theme?.name ?? ""
        // A name that nobody knows any more has the look of macOS.
        let isChosen = name == (Theme.named(chosen)?.name ?? "")
        return Button {
            chosen = name
        } label: {
            VStack(spacing: 4) {
                ThemePicture(shades: theme?.shades(isDark: scheme == .dark))
                    .frame(height: 52)
                    .clipShape(RoundedRectangle(cornerRadius: 7))
                    .overlay(
                        RoundedRectangle(cornerRadius: 7)
                            .strokeBorder(isChosen ? Color.accentColor : Color.primary.opacity(0.15),
                                lineWidth: isChosen ? 2 : 1))
                Text(theme?.name ?? "macOS").font(.caption).lineLimit(1)
                    .foregroundStyle(isChosen ? .primary : .secondary)
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(theme?.name ?? "macOS")
        .accessibilityAddTraits(isChosen ? .isSelected : [])
    }
}

/// Two panes with a few names. Nothing for the colors of macOS.
private struct ThemePicture: View {
    let shades: Shades?

    private func color(_ rgb: RGB?, _ system: NSColor) -> Color {
        Color(nsColor: rgb.map { NSColor(rgb: $0) } ?? system)
    }

    var body: some View {
        HStack(spacing: 4) {
            pane(isActive: true)
            pane(isActive: false)
        }
        .padding(6)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(color(shades?.window, .windowBackgroundColor))
    }

    private func pane(isActive: Bool) -> some View {
        let accent = color(shades?.accent, .controlAccentColor)
        let text = color(shades?.text, .labelColor)
        return VStack(alignment: .leading, spacing: 4) {
            Capsule().fill(text.opacity(0.75)).frame(width: 20, height: 3)
            Capsule().fill(isActive ? accent : text.opacity(0.4)).frame(height: 3)
            Capsule().fill(text.opacity(0.4)).frame(width: 14, height: 3)
        }
        .padding(5)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        .background(color(shades?.pane, .controlBackgroundColor), in: RoundedRectangle(cornerRadius: 4))
        .overlay(RoundedRectangle(cornerRadius: 4).strokeBorder(isActive ? accent : text.opacity(0.14)))
    }
}
