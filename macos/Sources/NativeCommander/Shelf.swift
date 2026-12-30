import Foundation

/// A part of the Drop Zone.
struct ShelfSection: Codable, Equatable {
    /// Empty until a person gives it one.
    var name = ""
    var isFolded = false
    var paths: [String] = []

    init(name: String = "", paths: [String] = []) { (self.name, self.paths) = (name, paths) }

    init(from decoder: any Decoder) throws {
        let from = try decoder.container(keyedBy: CodingKeys.self)
        from.read(.name, into: &name)
        from.read(.isFolded, into: &isFolded)
        from.read(.paths, into: &paths)
    }
}

/// The Drop Zone: files from anywhere that a person takes along to another folder. Only their paths are
/// kept, the files stay where they are.
@MainActor
final class Shelf {
    /// What the disk says about a path.
    struct Fact: Equatable, Sendable {
        /// Somebody has looked.
        var isKnown = false
        var exists = false
        var isFolder = false
        var size: UInt64 = 0
        var modified = 0
    }

    /// A place between two items.
    struct Spot: Equatable {
        var section = 0
        /// Nothing for the end.
        var index: Int?
    }

    static let mostItems = 300
    static let mostSections = 6

    private let store: Store
    /// What was there before something was taken off.
    private var before: [ShelfSection] = []
    private var facts: [String: Fact] = [:]
    /// On their way to another folder. They go from here when they have gone from there.
    private var leavers: Set<String> = []
    private var lastSection = 0
    private var isLooking = false
    private var hasToLookAgain = false

    /// Something was put in, taken off or moved.
    var onChange: () -> Void = {}
    /// The disk says something new.
    var onLook: () -> Void = {}

    init(store: Store) { self.store = store }

    private(set) var sections: [ShelfSection] {
        get { store.settings.shelf }
        set { store.settings.shelf = newValue.isEmpty ? [ShelfSection()] : newValue }
    }

    var paths: [String] { sections.flatMap(\.paths) }
    var count: Int { sections.reduce(0) { $0 + $1.paths.count } }
    /// Where new files go: to the section that was used last.
    var latest: Int { min(lastSection, sections.count - 1) }

    func contains(_ path: String) -> Bool { sections.contains { $0.paths.contains(path) } }

    /// "Section 2", if nobody has given it a name.
    func name(of section: Int) -> String {
        let name = sections[section].name
        return name.isEmpty ? "Section \(section + 1)" : name
    }

    private func changed(_ sections: [ShelfSection]) {
        self.sections = sections
        onChange()
        look()
    }

    // MARK: What a person does

    /// Puts files in, or moves them if they are there already. Returns how many of them are there now: no
    /// more than `mostItems` have room.
    @discardableResult
    func put(_ paths: [String], at spot: Spot? = nil) -> Int {
        var sections = sections
        let target = min(max(0, spot?.section ?? latest), sections.count - 1)
        var place = min(spot?.index ?? .max, sections[target].paths.count)
        let known = Set(self.paths)
        var coming: Set<String> = []
        var wanted: [String] = []
        var room = Self.mostItems - known.count
        for path in paths where !coming.contains(path) {
            if !known.contains(path) {
                guard room > 0 else { continue }
                room -= 1
            }
            coming.insert(path)
            wanted.append(path)
        }
        guard !wanted.isEmpty else { return 0 }
        place -= sections[target].paths[..<place].count(where: coming.contains)
        for index in sections.indices { sections[index].paths.removeAll(where: coming.contains) }
        sections[target].paths.insert(contentsOf: wanted, at: place)
        sections[target].isFolded = false
        lastSection = target
        changed(sections)
        return wanted.count
    }

    func remove(_ paths: [String]) {
        before = sections
        let gone = Set(paths)
        var sections = sections
        for index in sections.indices { sections[index].paths.removeAll(where: gone.contains) }
        changed(sections)
    }

    func clear() { remove(paths) }

    func addSection(_ name: String) {
        guard sections.count < Self.mostSections else { return }
        lastSection = sections.count
        changed(sections + [ShelfSection(name: name)])
    }

    func rename(section: Int, to name: String) {
        guard sections.indices.contains(section) else { return }
        sections[section].name = name
        onChange()
    }

    func remove(section: Int) {
        guard sections.indices.contains(section) else { return }
        before = sections
        var sections = sections
        sections.remove(at: section)
        changed(sections)
    }

    func fold(section: Int, _ isFolded: Bool) {
        guard sections.indices.contains(section) else { return }
        sections[section].isFolded = isFolded
        onChange()
    }

    /// Carries files one place up or down, also into the next section.
    func shift(_ paths: [String], up: Bool) {
        // They stay together, so the first or the last of them says where they stand.
        guard let edge = up ? paths.first : paths.last,
            let section = sections.firstIndex(where: { $0.paths.contains(edge) }),
            let index = sections[section].paths.firstIndex(of: edge)
        else { return }
        var spot = Spot(section: section, index: up ? index - 1 : index + 2)
        if up, index == 0 {
            guard section > 0 else { return }
            spot = Spot(section: section - 1)
        } else if !up, index + 1 == sections[section].paths.count {
            guard section + 1 < sections.count else { return }
            spot = Spot(section: section + 1, index: 0)
        }
        put(paths, at: spot)
    }

    /// What was taken off last comes back.
    func takeBack() {
        guard !before.isEmpty else { return }
        let sections = before
        before = []
        changed(sections)
    }

    // MARK: What the disk says

    func fact(_ path: String) -> Fact { facts[path] ?? Fact() }

    /// What was there and is not any more, as far as anybody knows.
    var missing: [String] { paths.filter { fact($0).isKnown && !fact($0).exists } }

    /// Looks for all files in the background: a network disk may let this wait for long.
    func look() {
        guard !isLooking else {
            hasToLookAgain = true
            return
        }
        let wanted = paths
        guard !wanted.isEmpty else {
            facts = [:]
            return
        }
        isLooking = true
        Task { [weak self] in
            let facts = await Paths.inBackground { Self.read(wanted) }
            self?.looked(facts)
        }
    }

    private func looked(_ facts: [String: Fact]) {
        isLooking = false
        let hasNews = facts != self.facts
        self.facts = facts
        let gone = Set(facts.filter { !$0.value.exists && leavers.contains($0.key) }.keys)
        if !gone.isEmpty {
            leavers.subtract(gone)
            for index in sections.indices where !gone.isDisjoint(with: sections[index].paths) {
                sections[index].paths.removeAll(where: gone.contains)
            }
            onChange()
        }
        if hasNews { onLook() }
        if hasToLookAgain {
            hasToLookAgain = false
            look()
        }
    }

    private nonisolated static func read(_ paths: [String]) -> [String: Fact] {
        var facts: [String: Fact] = [:]
        for path in paths {
            var about = stat()
            // A link that leads nowhere is there, too.
            let exists = stat(path, &about) == 0 || lstat(path, &about) == 0
            facts[path] = Fact(
                isKnown: true, exists: exists, isFolder: exists && about.st_mode & S_IFMT == S_IFDIR,
                size: exists ? UInt64(max(0, about.st_size)) : 0,
                modified: exists ? about.st_mtimespec.tv_sec : 0)
        }
        return facts
    }

    /// These files are being moved to another folder.
    func leave(_ paths: [String]) { leavers.formUnion(paths.filter(contains)) }

    func renamed(_ from: String, _ to: String) {
        var sections = sections
        for index in sections.indices {
            sections[index].paths = sections[index].paths.map { path in
                path == from ? to : inside(of: from, path).map { joined(to, $0) } ?? path
            }
        }
        if sections != self.sections { changed(sections) }
    }
}
