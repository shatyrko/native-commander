import Foundation

/// How the panes stand in the window: groups beside each other or below each other, and in every group one
/// or more panes in the other direction. That makes rows, columns, "one above two" and "a tall one beside
/// two".
struct Arrangement: Codable, Equatable {
    struct Group: Codable, Equatable {
        var share = 1.0
        /// The shares of its panes.
        var panes: [Double]
    }

    static let most = 4

    /// The groups stand below each other.
    private(set) var isStacked: Bool
    private(set) var groups: [Group]

    /// A group with this many panes for each number.
    init(stacked: Bool = false, _ groups: [Int] = [1, 1]) {
        isStacked = stacked
        self.groups = groups.map { Group(panes: Array(repeating: 1, count: $0)) }
    }

    /// The usual one if there is nothing sensible.
    init(from decoder: any Decoder) throws {
        self.init()
        let from = try decoder.container(keyedBy: CodingKeys.self)
        var (stacked, read) = (false, groups)
        from.read(.isStacked, into: &stacked)
        from.read(.groups, into: &read)
        let count = read.reduce(0) { $0 + $1.panes.count }
        let shares = read.flatMap { [$0.share] + $0.panes }
        guard (1...Self.most).contains(count), !read.contains(where: \.panes.isEmpty),
            shares.allSatisfy({ (0.0001..<10_000).contains($0) })
        else { return }
        (isStacked, groups) = (stacked, read)
    }

    static func beside(_ count: Int) -> Arrangement { .init(Array(repeating: 1, count: count)) }
    static func stacked(_ count: Int) -> Arrangement {
        .init(stacked: true, Array(repeating: 1, count: count))
    }

    /// The ready ones for this number of panes, the usual one first.
    static func ready(_ count: Int) -> [Arrangement] {
        func rows(_ groups: Int...) -> Arrangement { .init(stacked: true, groups) }
        func columns(_ groups: Int...) -> Arrangement { .init(groups) }
        switch count {
        case 1: return [beside(1)]
        case 2: return [beside(2), stacked(2)]
        case 3: return [beside(3), rows(1, 2), rows(2, 1), columns(1, 2), columns(2, 1), stacked(3)]
        default:
            return [
                beside(4), rows(2, 2), rows(1, 3), rows(3, 1), columns(1, 3), columns(3, 1), stacked(4),
            ]
        }
    }

    var count: Int { groups.reduce(0) { $0 + $1.panes.count } }

    /// Whether the panes stand in the same way, whatever their sizes are.
    func looksLike(_ other: Arrangement) -> Bool {
        isStacked == other.isStacked && groups.map(\.panes.count) == other.groups.map(\.panes.count)
    }

    // MARK: Places, from the top left

    private static func split(
        _ area: CGRect, stacked: Bool, _ shares: [Double], gap: CGFloat, least: CGFloat
    ) -> [CGRect] {
        let count = CGFloat(shares.count)
        let room = max(0, (stacked ? area.height : area.width) - gap * (count - 1))
        let least = min(least, (room / count).rounded(.down))
        let whole = shares.reduce(0, +)
        var lengths = shares.map { max(least, (room * $0 / whole).rounded()) }
        // What the narrow ones got too much, and what rounding has left, the widest one pays.
        var over = lengths.reduce(0, +) - room
        while over != 0, let widest = lengths.indices.max(by: { lengths[$0] < lengths[$1] }) {
            let by = min(over, lengths[widest] - least)
            if by == 0 { break }
            lengths[widest] -= by
            over -= by
        }
        var at = stacked ? area.minY : area.minX
        return lengths.map { length in
            defer { at += length + gap }
            return stacked
                ? CGRect(x: area.minX, y: at, width: area.width, height: length)
                : CGRect(x: at, y: area.minY, width: length, height: area.height)
        }
    }

    private func groupPlaces(_ area: CGRect, _ gap: CGFloat, _ least: CGFloat) -> [CGRect] {
        Self.split(area, stacked: isStacked, groups.map(\.share), gap: gap, least: least)
    }

    private func panePlaces(_ group: Int, _ area: CGRect, _ gap: CGFloat, _ least: CGFloat) -> [CGRect] {
        Self.split(area, stacked: !isStacked, groups[group].panes, gap: gap, least: least)
    }

    /// The places of the panes, by number. They are at least `least` wide and high if there is room.
    func places(in area: CGRect, gap: CGFloat, least: CGFloat) -> [CGRect] {
        groupPlaces(area, gap, least).enumerated().flatMap { panePlaces($0, $1, gap, least) }
    }

    /// The space between two neighbours, which a person can drag.
    struct Border: Equatable {
        var place: CGRect
        /// The one before the border.
        var group: Int
        /// The one before the border inside of that group; nothing for a border between two groups.
        var pane: Int?
        var isUpright: Bool
    }

    func borders(in area: CGRect, gap: CGFloat, least: CGFloat) -> [Border] {
        func after(_ place: CGRect, upright: Bool) -> CGRect {
            upright
                ? CGRect(x: place.maxX, y: place.minY, width: gap, height: place.height)
                : CGRect(x: place.minX, y: place.maxY, width: place.width, height: gap)
        }
        var borders: [Border] = []
        let places = groupPlaces(area, gap, least)
        for (group, place) in places.enumerated() {
            if group + 1 < places.count {
                borders.append(
                    Border(place: after(place, upright: !isStacked), group: group, isUpright: !isStacked))
            }
            for (pane, place) in panePlaces(group, place, gap, least).dropLast().enumerated() {
                borders.append(
                    Border(
                        place: after(place, upright: isStacked), group: group, pane: pane,
                        isUpright: isStacked))
            }
        }
        return borders
    }

    // MARK: Changing

    /// So close to the middle between its neighbours, a border stays there.
    private static let middleHolds = 0.02

    /// Shares what the two neighbours of a border have together; `wanted` is the part of the first.
    private mutating func share(_ border: Border, _ wanted: Double) {
        func parts(_ before: Double, _ after: Double) -> (Double, Double) {
            let wanted = abs(wanted - 0.5) < Self.middleHolds ? 0.5 : min(max(0.02, wanted), 0.98)
            let both = before + after
            return (both * wanted, both * (1 - wanted))
        }
        guard groups.indices.contains(border.group) else { return }
        if let pane = border.pane {
            var panes = groups[border.group].panes
            guard panes.indices.contains(pane + 1) else { return }
            (panes[pane], panes[pane + 1]) = parts(panes[pane], panes[pane + 1])
            groups[border.group].panes = panes
        } else if groups.indices.contains(border.group + 1) {
            let (one, two) = (border.group, border.group + 1)
            (groups[one].share, groups[two].share) = parts(groups[one].share, groups[two].share)
        }
    }

    /// Moves a border so that its middle is at this point. Only its two neighbours change.
    mutating func drag(_ border: Border, to point: CGPoint, in area: CGRect, gap: CGFloat, least: CGFloat) {
        let groups = groupPlaces(area, gap, least)
        guard groups.indices.contains(border.group) else { return }
        let places =
            border.pane == nil ? groups : panePlaces(border.group, groups[border.group], gap, least)
        let before = border.pane ?? border.group
        guard places.indices.contains(before + 1) else { return }
        let (one, two) = (places[before], places[before + 1])
        let start = border.isUpright ? one.minX : one.minY
        let room = max(1, (border.isUpright ? two.maxX : two.maxY) - start - gap)
        let at = (border.isUpright ? point.x : point.y) - gap / 2 - start
        let narrowest = min(least / room, 0.5)
        share(border, min(max(narrowest, at / room), 1 - narrowest))
    }

    /// Makes the two neighbours of a border equal.
    mutating func even(_ border: Border) { share(border, 0.5) }

    mutating func evenAll() {
        for index in groups.indices {
            groups[index] = Group(panes: groups[index].panes.map { _ in 1 })
        }
    }

    /// The new one joins the last group if that is a group already, and is a group of its own otherwise.
    mutating func addPane() {
        guard count < Self.most, let last = groups.last else { return }
        if last.panes.count > 1 {
            let usual = last.panes.reduce(0, +) / Double(last.panes.count)
            groups[groups.count - 1].panes.append(usual)
        } else {
            let usual = groups.map(\.share).reduce(0, +) / Double(groups.count)
            groups.append(Group(share: usual, panes: [1]))
        }
    }

    mutating func removePane(_ pane: Int) {
        guard count > 1 else { return }
        var pane = pane
        for index in groups.indices {
            if pane < groups[index].panes.count {
                groups[index].panes.remove(at: pane)
                if groups[index].panes.isEmpty { groups.remove(at: index) }
                return
            }
            pane -= groups[index].panes.count
        }
    }

    /// Rows become columns and the other way round.
    mutating func turn() { isStacked.toggle() }
}

extension KeyedDecodingContainer {
    /// Whatever is missing or makes no sense keeps its value.
    func read<T: Decodable>(_ key: Key, into value: inout T) {
        if let read = try? decode(T.self, forKey: key) { value = read }
    }
}
