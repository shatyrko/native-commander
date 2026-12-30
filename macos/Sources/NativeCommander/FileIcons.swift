import AppKit
import UniformTypeIdentifiers

/// Icons, kinds and tags of the system.
///
/// The first request for an icon can take the system a long time: after a restart its icon service was
/// seen to answer only after a minute. So everything is fetched in the background. Until an icon is there,
/// its rows show the icon of a plain file or folder, or none.
///
/// The icon of a file is chosen by its name alone. Folders and programs with an icon of their own are asked
/// for one by one, and so are the tags of the Finder.
@MainActor
final class FileIcons {
    struct Details: @unchecked Sendable {
        var icon: CGImage?
        /// The numbers of the colors, as the Finder counts them.
        var tags: [Int] = []
    }

    /// Called when something has arrived that rows have already asked for.
    var onArrival: () -> Void = {}
    /// What is in the files, for the grid.
    let thumbnails = Thumbnails()

    /// Whether the icon service of the system has answered, so that asking it does not block.
    var isServiceReady: Bool { !ready.isEmpty }
    /// Whether icons are still on their way.
    var isFetching: Bool { pending > 0 || isFetchingDetails || thumbnails.isFetching }

    private var pending = 0
    private struct Look: Hashable {
        let type: UTType
        var isLarge = false
    }
    private var ready: [Look: NSImage] = [:]
    private var requested: Set<Look> = []
    private var typeOfExtension: [String: UTType] = [:]
    private var kindOfExtension: [String: String] = [:]

    private struct Known {
        let icon: NSImage?
        let tags: [Int]
    }
    private var details: [String: Known] = [:]
    /// What is wanted, the newest last. The newest is on the screen, so it comes first.
    private var wanted: [String] = []
    private var isWanted: Set<String> = []
    private var isFetchingDetails = false
    private var isArrivalAnnounced = false

    private static let mostWanted = 200
    private static let mostKnown = 20_000
    private nonisolated static let queue = DispatchQueue(label: "icons", qos: .userInitiated)
    private nonisolated static let detailsQueue = DispatchQueue(label: "details", qos: .utility)

    init() {
        for type in [UTType.folder, .data, .symbolicLink] {
            request(Look(type: type))
        }
        thumbnails.onArrival = { [weak self] in self?.announceArrival() }
    }

    func icon(for row: FileRow, path: String) -> NSImage? {
        if let own = details[path]?.icon { return own }
        return icon(Look(type: type(of: row)))
    }

    /// By its name alone.
    func icon(named name: String, isFolder: Bool) -> NSImage? {
        let ending = nameParts(name).ending.lowercased()
        return icon(Look(type: isFolder ? .folder : ending.isEmpty ? .data : type(ofExtension: ending)))
    }

    /// For the grid, until there is a picture of the file.
    func largeIcon(for row: FileRow) -> NSImage? {
        icon(Look(type: type(of: row), isLarge: true))
    }

    private func icon(_ look: Look) -> NSImage? {
        if let icon = ready[look] { return icon }
        request(look)
        return look.type == .folder ? nil : ready[Look(type: .data, isLarge: look.isLarge)]
    }

    /// Whether the small icon in a list can show what is in the file.
    func hasPicture(_ row: FileRow) -> Bool {
        guard row.kind == .file, let ending = row.fileExtension else { return false }
        let type = type(ofExtension: ending)
        return type.conforms(to: .image) || type.conforms(to: .pdf)
    }

    func tags(of path: String) -> [Int] {
        details[path]?.tags ?? []
    }

    /// "PDF document", as the Finder says it.
    func kind(of row: FileRow) -> String {
        switch row.kind {
        case .folder where row.fileExtension == nil: return "Folder"
        case .link: return "Link"
        case .brokenLink: return "Broken Link"
        case .other: return "Special File"
        case .file, .folder: break
        }
        guard let text = row.fileExtension else { return "Document" }
        if let known = kindOfExtension[text] { return known }
        let type = UTType(
            filenameExtension: text, conformingTo: row.kind == .folder ? .directory : .data)
        let usual = row.kind == .folder ? "Folder" : "\(text.uppercased()) File"
        var kind = usual
        if let type, !type.isDynamic, let description = type.localizedDescription {
            // Some descriptions begin with a small letter, but the Finder shows a large one.
            kind = description.prefix(1).uppercased() + description.dropFirst()
        }
        // A folder called "backup.old" is a folder; "Mail.app" is more.
        if row.kind == .folder, type?.conforms(to: .package) != true { kind = usual }
        kindOfExtension[text] = kind
        return kind
    }

    // MARK: By type

    private func type(of row: FileRow) -> UTType {
        if row.isFolderLike { return .folder }
        if row.kind == .link || row.kind == .brokenLink { return .symbolicLink }
        return row.fileExtension.map(type(ofExtension:)) ?? .data
    }

    private func type(ofExtension text: String) -> UTType {
        if let known = typeOfExtension[text] { return known }
        // For an extension that nobody knows the system invents a type; it has no icon of its own.
        let found = UTType(filenameExtension: text)
        let type = found.map { $0.isDynamic ? .data : $0 } ?? .data
        typeOfExtension[text] = type
        return type
    }

    private func request(_ look: Look) {
        guard requested.insert(look).inserted else { return }
        pending += 1
        Task { [weak self] in
            let picture = await Self.fetch(look)
            guard let self else { return }
            pending -= 1
            guard let image = picture.image else { return }
            ready[look] = Self.image(image, side: look.isLarge ? 256 : 16)
            onArrival()
        }
    }

    private nonisolated static func fetch(_ look: Look) async -> Picture {
        await withCheckedContinuation { continuation in
            queue.async {
                let icon = NSWorkspace.shared.icon(for: look.type)
                continuation.resume(
                    returning: Picture(image: pixels(of: icon, side: look.isLarge ? 512 : 48)))
            }
        }
    }

    private struct Picture: @unchecked Sendable {
        let image: CGImage?
    }

    private static func image(_ pixels: CGImage, side: CGFloat = 16) -> NSImage {
        NSImage(cgImage: pixels, size: NSSize(width: side, height: side))
    }

    /// An icon as finished pixels. An `NSImage` of the system would be painted only when it is drawn,
    /// which is on the main thread.
    private nonisolated static func pixels(of icon: NSImage, side: CGFloat = 48) -> CGImage? {
        // 48 are enough for 24 points on a Retina screen.
        var size = NSRect(x: 0, y: 0, width: side, height: side)
        return icon.cgImage(forProposedRect: &size, context: nil, hints: nil)
    }

    // MARK: One by one

    /// Asks for the tags of a visible row, and for the icon if it is a folder or a program.
    func want(_ path: String) {
        guard details[path] == nil, isWanted.insert(path).inserted else { return }
        wanted.append(path)
        // Somebody scrolls fast: what was asked for first is out of sight.
        if wanted.count > Self.mostWanted { isWanted.remove(wanted.removeFirst()) }
        fetchDetails()
    }

    /// The tags or the icon may be different now.
    func forget(in folder: String) {
        details = details.filter { parentOf($0.key) != folder }
    }

    private func fetchDetails() {
        guard !isFetchingDetails, isServiceReady, !wanted.isEmpty else { return }
        isFetchingDetails = true
        let paths = Array(wanted.suffix(20))
        wanted.removeLast(paths.count)
        Task { [weak self] in
            let found = await Self.details(of: paths)
            guard let self else { return }
            isFetchingDetails = false
            if details.count > Self.mostKnown { details.removeAll() }
            for (path, one) in zip(paths, found) {
                isWanted.remove(path)
                details[path] = Known(icon: one.icon.map { Self.image($0) }, tags: one.tags)
            }
            if found.contains(where: { $0.icon != nil || !$0.tags.isEmpty }) { announceArrival() }
            fetchDetails()
        }
    }

    /// Many arrive in a row, and the rows are drawn once for all of them.
    private func announceArrival() {
        guard !isArrivalAnnounced else { return }
        isArrivalAnnounced = true
        Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(30))
            self?.isArrivalAnnounced = false
            self?.onArrival()
        }
    }

    private nonisolated static func details(of paths: [String]) async -> [Details] {
        await withCheckedContinuation { continuation in
            detailsQueue.async {
                continuation.resume(returning: paths.map { look(at: $0) })
            }
        }
    }

    /// Asking the icon service costs far more than looking for a reason to ask it, and nearly all folders
    /// look alike.
    private nonisolated static func hasOwnIcon(_ folder: String, _ notes: [String]) -> Bool {
        // The folders of the system and of the person, such as Applications and Downloads.
        let parent = parentOf(folder)
        if parent == "/" || parent == "/Users" || parent == "/System" || parent == NSHomeDirectory() {
            return true
        }
        // A program, or another folder that looks like a file.
        if !nameParts(nameOf(folder)).ending.isEmpty { return true }
        // An icon that somebody has given to it, and since macOS 26 the color of its tag or a sign on it.
        return notes.contains { note in
            note == Tags.attribute || note == "com.apple.FinderInfo" || note.hasPrefix("com.apple.icon")
        }
    }

    /// The names of the extended attributes.
    private nonisolated static func notes(on path: String) -> [String] {
        let length = listxattr(path, nil, 0, 0)
        guard length > 0 else { return [] }
        var names = [CChar](repeating: 0, count: length)
        let read = listxattr(path, &names, length, 0)
        guard read > 0 else { return [] }
        return names.prefix(read).split(separator: 0).map { name in
            String(decoding: name.map(UInt8.init(bitPattern:)), as: UTF8.self)
        }
    }

    private nonisolated static func look(at path: String) -> Details {
        autoreleasepool {
            var details = Details()
            var about = stat()
            guard stat(path, &about) == 0 else { return details }
            let notes = notes(on: path)
            if notes.contains(Tags.attribute) { details.tags = Tags.colors(of: path) }
            if about.st_mode & S_IFMT == S_IFDIR, hasOwnIcon(path, notes) {
                details.icon = pixels(of: NSWorkspace.shared.icon(forFile: path))
            }
            return details
        }
    }
}

/// The tags of the Finder. They are stored beside a file, and the Finder and Spotlight see them at once.
enum Tags {
    /// In the order of the Finder: the number of a color there, and its usual name.
    static let usual: [(number: Int, name: String)] = [
        (6, "Red"), (7, "Orange"), (5, "Yellow"), (2, "Green"), (4, "Blue"), (3, "Purple"),
        (1, "Gray"),
    ]

    static func color(_ number: Int) -> NSColor? {
        switch number {
        case 1: .systemGray
        case 2: .systemGreen
        case 3: .systemPurple
        case 4: .systemBlue
        case 5: .systemYellow
        case 6: .systemRed
        case 7: .systemOrange
        default: nil
        }
    }

    static let attribute = "com.apple.metadata:_kMDItemUserTags"

    /// Each is a name, and after a line break the number of its color.
    private static func stored(_ path: String) -> [String] { list(attribute, of: path) }

    /// A list of texts that the system keeps beside a file.
    static func list(_ attribute: String, of path: String) -> [String] {
        let length = getxattr(path, attribute, nil, 0, 0, 0)
        guard length > 0 else { return [] }
        var data = Data(count: length)
        let read = data.withUnsafeMutableBytes {
            getxattr(path, attribute, $0.baseAddress, length, 0, 0)
        }
        guard read == length,
            let list = try? PropertyListSerialization.propertyList(from: data, format: nil)
        else { return [] }
        return list as? [String] ?? []
    }

    static func colors(of path: String) -> [Int] {
        stored(path).compactMap { tag in
            tag.split(separator: "\n").dropFirst().first.flatMap { Int($0) }
        }.filter { color($0) != nil }
    }

    static func names(of path: String) -> [String] {
        stored(path).compactMap { $0.split(separator: "\n").first.map(String.init) }
    }

    /// Lets the system write them, so that it also tells everybody else.
    static func set(_ names: [String], of path: String) throws {
        try (URL(fileURLWithPath: path) as NSURL).setResourceValue(names, forKey: .tagNamesKey)
    }
}
