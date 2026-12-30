import SwiftUI

/// The way of a job as a field that fills up, with the speed that it had at each place as its upper edge.
struct SpeedCurve: View {
    let speeds: [UInt64]
    let share: Double

    var body: some View {
        Canvas { context, size in
            let done = size.width * min(max(share, 0), 1)
            context.fill(Path(CGRect(origin: .zero, size: size)), with: .color(.primary.opacity(0.07)))
            context.fill(
                Path(CGRect(x: 0, y: 0, width: done, height: size.height)),
                with: .color(.accentColor.opacity(0.16)))
            let points = Self.points(speeds, in: CGSize(width: done, height: size.height), whole: size.width)
            guard let first = points.first, let last = points.last else { return }
            var line = Path()
            line.move(to: first)
            points.dropFirst().forEach { line.addLine(to: $0) }
            var field = line
            field.addLine(to: CGPoint(x: last.x, y: size.height))
            field.addLine(to: CGPoint(x: first.x, y: size.height))
            field.closeSubpath()
            context.fill(field, with: .color(.accentColor.opacity(0.3)))
            context.stroke(line, with: .color(.accentColor), lineWidth: 1.5)
        }
        .clipShape(RoundedRectangle(cornerRadius: 6))
        .accessibilityElement()
        .accessibilityLabel("Speed")
        .accessibilityValue(share.formatted(.percent.precision(.fractionLength(0))))
    }

    /// The curve from the left edge to where the job is now. `size` is what is done of the `whole` width.
    static func points(_ speeds: [UInt64], in size: CGSize, whole: CGFloat) -> [CGPoint] {
        guard let best = speeds.max(), best > 0 else { return [] }
        var points: [CGPoint] = []
        for (index, speed) in speeds.enumerated() where speed > 0 {
            let y = size.height - size.height * 0.86 * CGFloat(speed) / CGFloat(best)
            if points.isEmpty { points.append(CGPoint(x: 0, y: y)) }
            points.append(CGPoint(x: min(size.width, whole * CGFloat(index) / 99), y: y))
        }
        if let last = points.last { points.append(CGPoint(x: size.width, y: last.y)) }
        return points
    }
}
