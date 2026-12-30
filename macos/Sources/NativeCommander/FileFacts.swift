import AppKit
import CoreServices
import UniformTypeIdentifiers

/// What the system knows about a file, without looking into it.
struct FileFacts: Sendable, Equatable {
    var path: String
    var exists = false
    var isFolder = false
    /// A folder that macOS shows as one file, such as a program.
    var isPackage = false
    /// It is in an archive, which knows only its size and its date.
    var isPacked = false
    /// "PDF document"
    var kind = ""
    /// Where a link goes.
    var leadsTo: String?
    var size: UInt64 = 0
    var created: Date?
    var modified: Date?
    var opened: Date?
    var user = ""
    var group = ""
    /// The twelve bits of the permissions.
    var mode: UInt32 = 0
    var tags: [String] = []
    /// The web page and the like where it came from.
    var from: String?
    /// What Spotlight knows, such as the size of a picture.
    var more: [Fact] = []

    /// Whether the system can show what is in it.
    var hasContents: Bool { !isFolder || isPackage }

    struct Fact: Sendable, Equatable {
        let name: String
        let value: String
    }

    /// A disk can take its time for the answer.
    static func read(_ path: String) async -> FileFacts {
        await withCheckedContinuation { continuation in
            DispatchQueue.global(qos: .userInitiated).async {
                continuation.resume(returning: autoreleasepool { look(at: path) })
            }
        }
    }

    private static func look(at path: String) -> FileFacts {
        var facts = FileFacts(path: path)
        var about = stat()
        guard lstat(path, &about) == 0 else {
            // On the way to it is a file, and that may be an archive.
            return errno == ENOTDIR ? packed(path) : facts
        }
        facts.exists = true
        if about.st_mode & S_IFMT == S_IFLNK {
            facts.leadsTo = try? FileManager.default.destinationOfSymbolicLink(atPath: path)
            // Of a link everything else is about what it leads to, if that is there.
            var target = stat()
            if stat(path, &target) == 0 { about = target }
        }
        facts.isFolder = about.st_mode & S_IFMT == S_IFDIR
        facts.size = UInt64(clamping: about.st_size)
        facts.created = date(about.st_birthtimespec)
        facts.modified = date(about.st_mtimespec)
        facts.opened = date(about.st_atimespec)
        facts.mode = UInt32(about.st_mode) & 0o7777
        facts.user = user(about.st_uid)
        facts.group = group(about.st_gid)
        let url = URL(fileURLWithPath: path)
        facts.isPackage =
            facts.isFolder && (try? url.resourceValues(forKeys: [.isPackageKey]))?.isPackage == true
        let kind = try? url.resourceValues(forKeys: [.localizedTypeDescriptionKey])
        facts.kind = (kind?.localizedTypeDescription).map { $0.prefix(1).uppercased() + $0.dropFirst() } ?? ""
        facts.tags = Tags.names(of: path)
        facts.from = Tags.list("com.apple.metadata:kMDItemWhereFroms", of: path).first { !$0.isEmpty }
        facts.more = known(path)
        return facts
    }

    private static func packed(_ path: String) -> FileFacts {
        var facts = FileFacts(path: path)
        guard let listing = try? Listing(path: parentOf(path)), let id = listing.find(nameOf(path)),
            let row = listing.entry(id)
        else { return facts }
        (facts.exists, facts.isPacked, facts.isFolder) = (true, true, row.isFolderLike)
        facts.size = UInt64(clamping: row.size ?? 0)
        facts.modified = row.modified
        let type = row.isFolderLike ? UTType.folder : row.fileExtension.flatMap { UTType(filenameExtension: $0) }
        facts.kind = (type?.localizedDescription).map { $0.prefix(1).uppercased() + $0.dropFirst() } ?? ""
        return facts
    }

    private static func date(_ time: timespec) -> Date? {
        time.tv_sec > 0 ? Date(timeIntervalSince1970: Double(time.tv_sec)) : nil
    }

    private static func user(_ id: uid_t) -> String {
        var (entry, found) = (passwd(), UnsafeMutablePointer<passwd>?.none)
        var room = [CChar](repeating: 0, count: 4096)
        guard getpwuid_r(id, &entry, &room, room.count, &found) == 0, found != nil else { return "\(id)" }
        return String(cString: entry.pw_name)
    }

    private static func group(_ id: gid_t) -> String {
        var (entry, found) = (CNativeGroup(), UnsafeMutablePointer<CNativeGroup>?.none)
        var room = [CChar](repeating: 0, count: 16384)
        guard getgrgid_r(id, &entry, &room, room.count, &found) == 0, found != nil else { return "\(id)" }
        return String(cString: entry.gr_name)
    }

    private typealias CNativeGroup = Darwin.group

    private static func known(_ path: String) -> [Fact] {
        guard let item = MDItemCreate(nil, path as CFString) else { return [] }
        func value(_ name: String) -> Any? { MDItemCopyAttribute(item, name as CFString) }
        var facts: [Fact] = []
        if let width = value("kMDItemPixelWidth") as? Int, let height = value("kMDItemPixelHeight") as? Int {
            facts.append(Fact(name: "Dimensions", value: "\(width) × \(height)"))
        }
        if let seconds = value("kMDItemDurationSeconds") as? Double, seconds >= 1 {
            let time = Duration.seconds(seconds.rounded())
            facts.append(
                Fact(
                    name: "Duration",
                    value: time.formatted(.time(pattern: seconds >= 3600 ? .hourMinuteSecond : .minuteSecond))))
        }
        if let pages = value("kMDItemNumberOfPages") as? Int {
            facts.append(Fact(name: "Pages", value: pages.formatted()))
        }
        if let version = value("kMDItemVersion") as? String, !version.isEmpty {
            facts.append(Fact(name: "Version", value: version))
        }
        return facts
    }

    /// "rw-r--r--", as `ls` writes it.
    static func letters(_ mode: UInt32) -> String {
        var letters = ""
        for shift in stride(from: UInt32(6), through: 0, by: -3) {
            letters += mode >> shift & 4 != 0 ? "r" : "-"
            letters += mode >> shift & 2 != 0 ? "w" : "-"
            // The special bits are written in place of the x.
            let runs = mode >> shift & 1 != 0
            let mark = shift == 0 ? "t" : "s"
            if mode >> (9 + shift / 3) & 1 != 0 {
                letters += runs ? mark : mark.uppercased()
            } else {
                letters += runs ? "x" : "-"
            }
        }
        return letters
    }
}
