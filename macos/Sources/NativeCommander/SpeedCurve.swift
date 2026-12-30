import SwiftUI

/// The way of a job as a field that fills up, with the speed that it had at each place as its upper edge.
struct SpeedCurve: View {
    let speeds: [UInt64]
    let share: Double

    var body: some View {
        ZStack {
            Rectangle().fill(.primary.opacity(0.07))
            Part(speeds: speeds, share: share, kind: .done).fill(Color.accentColor.opacity(0.16))
            Part(speeds: speeds, share: share, kind: .field).fill(Color.accentColor.opacity(0.3))
            Part(speeds: speeds, share: share, kind: .line).stroke(Color.accentColor, lineWidth: 1.5)
        }
        .clipShape(RoundedRectangle(cornerRadius: 6))
        .accessibilityElement()
        .accessibilityLabel("Speed")
        .accessibilityValue(share.formatted(.percent.precision(.fractionLength(0))))
    }

    /// A `Canvas` would need a graphics chip, which not every virtual computer has.
    private struct Part: Shape {
        enum Kind { case done, field, line }

        let speeds: [UInt64]
        let share: Double
        let kind: Kind

        nonisolated func path(in rect: CGRect) -> Path {
            let done = CGSize(width: rect.width * min(max(share, 0), 1), height: rect.height)
            if kind == .done { return Path(CGRect(origin: .zero, size: done)) }
            let points = SpeedCurve.points(speeds, in: done, whole: rect.width)
            guard let first = points.first, let last = points.last else { return Path() }
            var path = Path()
            path.addLines(points)
            if kind == .field {
                path.addLine(to: CGPoint(x: last.x, y: done.height))
                path.addLine(to: CGPoint(x: first.x, y: done.height))
                path.closeSubpath()
            }
            return path
        }
    }

    /// The curve from the left edge to where the job is now. `size` is what is done of the `whole` width.
    nonisolated static func points(_ speeds: [UInt64], in size: CGSize, whole: CGFloat) -> [CGPoint] {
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
