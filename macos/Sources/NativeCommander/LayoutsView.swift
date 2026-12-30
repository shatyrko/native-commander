import SwiftUI

/// Pictures of all ways in which panes can stand, what can be done with the ones that are there, and the
/// Workspaces. The mouse and the arrow keys choose.
struct LayoutsView: View {
    enum Choice: Equatable {
        case arrangement(Arrangement)
        case add, remove, turn, even, back, save
        case open(Int), update(Int), rename(Int), delete(Int)
    }

    let now: Arrangement
    let workspaces: [Workspace]
    let canAdd: Bool
    let canRemove: Bool
    let canGoBack: Bool
    let choose: (Choice) -> Void

    @State private var current: Choice?
    @FocusState private var hasKeys: Bool

    /// Everything that can be chosen, line by line.
    private var lines: [[Choice]] {
        var lines = (1...Arrangement.most).map { Arrangement.ready($0).map(Choice.arrangement) }
        lines.append((canAdd ? [.add] : []) + (canRemove ? [.remove] : []))
        lines.append(canRemove ? [.turn, .even] : [])
        lines.append(canGoBack ? [.back] : [])
        lines += workspaces.indices.map { [.open($0)] }
        lines.append([.save])
        return lines.filter { !$0.isEmpty }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            ForEach(1...Arrangement.most, id: \.self) { count in
                VStack(alignment: .leading, spacing: 4) {
                    title(count == 1 ? "One Pane" : "\(count) Panes")
                    HStack(spacing: 6) {
                        ForEach(Array(Arrangement.ready(count).enumerated()), id: \.offset) { _, one in
                            tile(one)
                        }
                    }
                }
            }
            Divider()
            VStack(alignment: .leading, spacing: 1) {
                title("These Panes")
                HStack(spacing: 6) {
                    line(.add, "Add Pane", "plus.rectangle", isPossible: canAdd)
                    line(.remove, "Remove Pane", "minus.rectangle", isPossible: canRemove)
                }
                HStack(spacing: 6) {
                    line(.turn, "Turn", "rotate.right", isPossible: canRemove)
                    line(.even, "Equal Sizes", "rectangle.split.2x1", isPossible: canRemove)
                }
                if canGoBack { line(.back, "Back to Previous View", "arrow.uturn.backward") }
            }
            Divider()
            VStack(alignment: .leading, spacing: 1) {
                title("Workspaces")
                ForEach(Array(workspaces.enumerated()), id: \.offset) { index, workspace in
                    line(.open(index), workspace.name, "", picture: workspace.view.arrangement)
                        .contextMenu {
                            Button("Open") { choose(.open(index)) }
                            Button("Update with This View") { choose(.update(index)) }
                            Button("Rename…") { choose(.rename(index)) }
                            Divider()
                            Button("Delete", role: .destructive) { choose(.delete(index)) }
                        }
                }
                line(.save, "Save This View…", "plus")
            }
        }
        .padding(14)
        .frame(width: 400)
        .fixedSize()
        .focusable()
        .focusEffectDisabled()
        .focused($hasKeys)
        .onAppear {
            hasKeys = true
            current = lines.joined().first {
                if case .arrangement(let one) = $0 { one.looksLike(now) } else { false }
            }
        }
        .onKeyPress(.downArrow) { move(0, 1) }
        .onKeyPress(.upArrow) { move(0, -1) }
        .onKeyPress(.rightArrow) { move(1, 0) }
        .onKeyPress(.leftArrow) { move(-1, 0) }
        .onKeyPress(.return) { chooseCurrent() }
        .onKeyPress(.space) { chooseCurrent() }
    }

    private func chooseCurrent() -> KeyPress.Result {
        guard let current else { return .ignored }
        choose(current)
        return .handled
    }

    private func move(_ x: Int, _ y: Int) -> KeyPress.Result {
        let lines = lines
        guard let current, let row = lines.firstIndex(where: { $0.contains(current) }),
            let column = lines[row].firstIndex(of: current)
        else {
            current = lines.first?.first
            return .handled
        }
        let next = lines[min(max(0, row + y), lines.count - 1)]
        self.current = next[min(max(0, column + x), next.count - 1)]
        return .handled
    }

    private func title(_ text: String) -> some View {
        Text(text).font(.subheadline).foregroundStyle(.secondary)
    }

    private func tile(_ one: Arrangement) -> some View {
        let choice = Choice.arrangement(one)
        let (isCurrent, isNow) = (current == choice, one.looksLike(now))
        return ArrangementPicture(arrangement: one)
            .foregroundStyle(
                isCurrent ? AnyShapeStyle(.white) : AnyShapeStyle(isNow ? .primary : .secondary))
            .padding(7)
            .frame(width: 48, height: 36)
            .background(
                isCurrent ? AnyShapeStyle(Color.accentColor) : AnyShapeStyle(.quaternary.opacity(0.6)),
                in: .rect(cornerRadius: 7)
            )
            .overlay {
                if isNow { RoundedRectangle(cornerRadius: 7).strokeBorder(Color.accentColor, lineWidth: 1.5) }
            }
            .contentShape(Rectangle())
            .onTapGesture { choose(choice) }
            .onHover { if $0 { current = choice } }
            .accessibilityElement()
            .accessibilityLabel(one.spoken)
            .accessibilityAddTraits(isNow ? [.isButton, .isSelected] : .isButton)
            .accessibilityAction { choose(choice) }
    }

    private func line(
        _ choice: Choice, _ text: String, _ symbol: String, picture: Arrangement? = nil,
        isPossible: Bool = true
    ) -> some View {
        let isCurrent = current == choice && isPossible
        return HStack(spacing: 8) {
            Group {
                if let picture {
                    ArrangementPicture(arrangement: picture).frame(width: 20, height: 14)
                } else {
                    Image(systemName: symbol)
                }
            }
            .frame(width: 22)
            .foregroundStyle(isCurrent ? AnyShapeStyle(.white) : AnyShapeStyle(.secondary))
            Text(text).lineLimit(1).truncationMode(.middle)
                .foregroundStyle(isCurrent ? AnyShapeStyle(.white) : AnyShapeStyle(.primary))
            Spacer(minLength: 0)
        }
        .padding(.horizontal, 6)
        .frame(height: 26)
        .background(
            isCurrent ? AnyShapeStyle(Color.accentColor) : AnyShapeStyle(.clear),
            in: .rect(cornerRadius: 6)
        )
        .opacity(isPossible ? 1 : 0.4)
        .contentShape(Rectangle())
        .onTapGesture { if isPossible { choose(choice) } }
        .onHover { if $0, isPossible { current = choice } }
        .accessibilityElement(children: .combine)
        .accessibilityAddTraits(.isButton)
        .accessibilityAction { if isPossible { choose(choice) } }
    }
}

/// The panes of an arrangement as small tiles. Not a `Canvas`: that needs a graphics chip, which not every
/// virtual computer has.
struct ArrangementPicture: Shape {
    let arrangement: Arrangement

    nonisolated func path(in rect: CGRect) -> Path {
        var path = Path()
        for pane in arrangement.places(in: rect, gap: 2, least: 1) {
            path.addRoundedRect(in: pane, cornerSize: CGSize(width: 1.5, height: 1.5))
        }
        return path
    }
}

extension Arrangement {
    /// For people who do not see the picture.
    var spoken: String {
        let counts = groups.map { "\($0.panes.count)" }.joined(separator: " and ")
        if count == 1 { return "One pane" }
        if groups.allSatisfy({ $0.panes.count == 1 }) {
            return "\(count) panes, \(isStacked ? "stacked" : "side by side")"
        }
        return "\(count) panes, \(isStacked ? "rows" : "columns") of \(counts)"
    }
}
