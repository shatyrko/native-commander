import AppKit
import Observation

struct Favorite: Codable, Equatable {
    var path: String
    /// Empty for the name of the folder itself.
    var name = ""
}

/// What the person has chosen. Everything here can be changed in the window of the settings.
struct Settings: Codable, Equatable {
    enum Mode: String, Codable, CaseIterable {
        case auto, light, dark
    }

    /// How the pane that gets the keys is shown.
    enum PaneStyle: String, Codable, CaseIterable {
        case outline, painted
    }

    enum ReturnKey: String, Codable, CaseIterable {
        case opens, renames
    }

    var mode = Mode.auto
    /// The name of a `Theme`; empty for the colors of macOS.
    var theme = ""
    /// A theme with the accent color that is chosen in macOS instead of its own.
    var accentOfSystem = false
    var paneStyle = PaneStyle.outline
    /// The size of the text in the lists, in points.
    var textSize = 13.0
    var hiddenShown = false
    /// How large the folders in a list are is counted by itself, except on a network.
    var sizesCounted = false
    /// Photos and PDF files in a list show what is in them. The icons of the grid always do.
    var picturesShown = true
    /// Below the files of a small folder.
    var readmeShown = true
    var striped = true
    var tabStripAlways = false
    var restoreTabs = true
    var recentShown = true
    var returnKey = ReturnKey.opens
    var askBeforeCopy = true
    var askBeforeTrash = false
    var checkCopies = Operations.Check.moves
    /// The names that were left out of a copy last.
    var leaveOut = "node_modules; .git; *.tmp"
    var showDone = true
    /// The path of a program; empty for the one that macOS uses for a file.
    var editor = ""
    /// The path of a shell; empty for the one that the person has chosen in macOS.
    var terminalShell = ""
    /// A family; empty for the one of the system.
    var terminalFont = ""
    var terminalFontSize = TerminalChoice().fontSize
    /// How many lines above the screen are kept.
    var terminalHistory = TerminalChoice().history
    /// Option with a letter is for the program in the terminal, and writes no other sign.
    var terminalOption = false
    /// Return on an archive shows what is in it. Otherwise it goes to its program.
    var archivesOpened = true
    /// How the last archive was made: the numbers of `PackModel`.
    var packFormat: UInt32 = 0
    var packLevel: UInt32 = 1
    var packToOther = false
    /// How pictures were converted last: the choices of `PicturesModel`.
    var pictureFormat: PictureFiles.Format?
    var pictureQuality = 1
    var pictureSize = 0
    var picturesToOther = false
    /// A picture is left out if the name of its new file is taken.
    var pictureLeavesOut = false
    /// New PDF files go into the other pane.
    var pdfToOther = false
    /// How small PDF files were made last: a place in `ShrinkModel.finenesses`.
    var pdfFineness = 1
    /// Where files were sent last in Obsidian.
    var vault = ""
    /// In that vault; empty for its top.
    var vaultFolder = ""
    var openInObsidian = true
    var favorites = Settings.usualFavorites
    /// Which are kept in the sidebar.
    var servers: [Server] = []
    /// The Drop Zone. There is always one section.
    var shelf = [ShelfSection()]
    /// A way into it at the edge of the panes, while files are dragged.
    var shelfAtEdge = true
    var workspaces: [Workspace] = []
    /// The keys of a command that differ from the usual ones.
    var keys: [String: [String]] = [:]

    init() {}

    /// Whatever is missing or makes no sense keeps its usual value.
    init(from decoder: any Decoder) throws {
        self.init()
        let from = try decoder.container(keyedBy: CodingKeys.self)
        from.read(.mode, into: &mode)
        from.read(.theme, into: &theme)
        from.read(.accentOfSystem, into: &accentOfSystem)
        from.read(.paneStyle, into: &paneStyle)
        from.read(.textSize, into: &textSize)
        textSize = min(max(textSize, Self.textSizes.lowerBound), Self.textSizes.upperBound)
        from.read(.hiddenShown, into: &hiddenShown)
        from.read(.striped, into: &striped)
        from.read(.tabStripAlways, into: &tabStripAlways)
        from.read(.restoreTabs, into: &restoreTabs)
        from.read(.recentShown, into: &recentShown)
        from.read(.returnKey, into: &returnKey)
        from.read(.askBeforeCopy, into: &askBeforeCopy)
        from.read(.askBeforeTrash, into: &askBeforeTrash)
        from.read(.checkCopies, into: &checkCopies)
        from.read(.leaveOut, into: &leaveOut)
        from.read(.showDone, into: &showDone)
        from.read(.editor, into: &editor)
        from.read(.terminalShell, into: &terminalShell)
        from.read(.terminalFont, into: &terminalFont)
        from.read(.terminalFontSize, into: &terminalFontSize)
        let sizes = Self.terminalFontSizes
        terminalFontSize = min(max(terminalFontSize, sizes.lowerBound), sizes.upperBound)
        from.read(.terminalHistory, into: &terminalHistory)
        terminalHistory = min(max(terminalHistory, 0), 1_000_000)
        from.read(.terminalOption, into: &terminalOption)
        from.read(.archivesOpened, into: &archivesOpened)
        from.read(.packFormat, into: &packFormat)
        from.read(.packLevel, into: &packLevel)
        from.read(.packToOther, into: &packToOther)
        from.read(.pictureFormat, into: &pictureFormat)
        from.read(.pictureQuality, into: &pictureQuality)
        from.read(.pictureSize, into: &pictureSize)
        from.read(.picturesToOther, into: &picturesToOther)
        from.read(.pictureLeavesOut, into: &pictureLeavesOut)
        from.read(.pdfToOther, into: &pdfToOther)
        from.read(.pdfFineness, into: &pdfFineness)
        from.read(.vault, into: &vault)
        from.read(.vaultFolder, into: &vaultFolder)
        from.read(.openInObsidian, into: &openInObsidian)
        from.read(.favorites, into: &favorites)
        from.read(.servers, into: &servers)
        from.read(.shelf, into: &shelf)
        if shelf.isEmpty { shelf = [ShelfSection()] }
        from.read(.shelfAtEdge, into: &shelfAtEdge)
        from.read(.workspaces, into: &workspaces)
        from.read(.keys, into: &keys)
    }

    static let textSizes = 10.0...24.0
    static let terminalFontSizes = 8.0...32.0

    static var usualFavorites: [Favorite] {
        let home = NSHomeDirectory()
        let folders = ["Desktop", "Documents", "Downloads", "Pictures"].map { joined(home, $0) }
        return ["/Applications", home].map { Favorite(path: $0) }
            + folders.map { Favorite(path: $0) }
    }
}

/// The panes, how they stand, and what each of them shows.
struct ViewState: Codable, Equatable {
    struct Tab: Codable, Equatable {
        var folder: String
        var sort = Column.name.rawValue
        var descending = false
        var mode = ViewMode.list

        init(
            folder: String, sort: String = Column.name.rawValue, descending: Bool = false,
            mode: ViewMode = .list
        ) {
            (self.folder, self.sort, self.descending, self.mode) = (folder, sort, descending, mode)
        }

        init(from decoder: any Decoder) throws {
            let from = try decoder.container(keyedBy: CodingKeys.self)
            folder = try from.decode(String.self, forKey: .folder)
            from.read(.sort, into: &sort)
            from.read(.descending, into: &descending)
            from.read(.mode, into: &mode)
        }
    }

    struct Pane: Codable, Equatable {
        var tabs: [Tab] = []
        var current = 0
        var hiddenColumns: [String] = [Column.kind.rawValue]
        var widths: [String: Double] = [:]
        /// The name of the color on its ground.
        var tint = ""
        /// The side of a picture in the grid.
        var tile = 96.0

        init() {}

        init(from decoder: any Decoder) throws {
            let from = try decoder.container(keyedBy: CodingKeys.self)
            from.read(.tabs, into: &tabs)
            from.read(.current, into: &current)
            from.read(.hiddenColumns, into: &hiddenColumns)
            from.read(.widths, into: &widths)
            from.read(.tint, into: &tint)
            from.read(.tile, into: &tile)
        }
    }

    var arrangement = Arrangement()
    var panes: [Pane] = []
    var active = 0
    /// The pane into which files go from the active one.
    var destination = 1
    var inStep = false
    /// The file under the cursor is shown in place of the other pane.
    var preview = false

    init(_ arrangement: Arrangement = Arrangement()) { self.arrangement = arrangement }

    init(from decoder: any Decoder) throws {
        let from = try decoder.container(keyedBy: CodingKeys.self)
        from.read(.arrangement, into: &arrangement)
        from.read(.panes, into: &panes)
        from.read(.active, into: &active)
        from.read(.destination, into: &destination)
        from.read(.inStep, into: &inStep)
        from.read(.preview, into: &preview)
    }
}

/// A view that a person has given a name.
struct Workspace: Codable, Equatable {
    var name: String
    var view: ViewState
}

/// What was open last time. It may be lost without harm.
struct WindowState: Codable {
    var view = ViewState()
    var onePane = false
    var inspector = false
    var shelf = false
    var terminal = false
    var terminalHeight = 260.0
    var recent: [String] = []

    init() {}

    init(from decoder: any Decoder) throws {
        let from = try decoder.container(keyedBy: CodingKeys.self)
        from.read(.view, into: &view)
        from.read(.onePane, into: &onePane)
        from.read(.inspector, into: &inspector)
        from.read(.shelf, into: &shelf)
        from.read(.terminal, into: &terminal)
        from.read(.terminalHeight, into: &terminalHeight)
        from.read(.recent, into: &recent)
    }
}

/// Keeps the settings and what was open in one folder, ~/.native-commander. The variable
/// NATIVE_COMMANDER_HOME names another one, which the tests need.
@MainActor
@Observable
final class Store {
    let folder: String

    var settings: Settings {
        didSet {
            guard settings != oldValue else { return }
            onSettingsChange(oldValue)
            save()
        }
    }
    @ObservationIgnored var state: WindowState
    @ObservationIgnored var onSettingsChange: (Settings) -> Void = { _ in }
    @ObservationIgnored private var later: Task<Void, Never>?

    var isKept: Bool { !isTemporary }
    /// Nothing is written, so that a measurement or a picture leaves nothing behind.
    @ObservationIgnored private let isTemporary: Bool

    init(folder: String? = nil, isTemporary: Bool = false) {
        self.isTemporary = isTemporary
        let own = ProcessInfo.processInfo.environment["NATIVE_COMMANDER_HOME"] ?? ""
        let folder =
            folder ?? (own.isEmpty ? joined(NSHomeDirectory(), ".native-commander") : own)
        self.folder = folder
        settings = Self.read(joined(folder, "settings.json")) ?? Settings()
        state = Self.read(joined(folder, "state.json")) ?? WindowState()
    }

    /// Writes both a moment later, so that ten changes in a row are written once.
    func save() {
        guard !isTemporary else { return }
        later?.cancel()
        later = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(600))
            if !Task.isCancelled { self?.saveNow() }
        }
    }

    func saveNow() {
        later?.cancel()
        later = nil
        guard !isTemporary else { return }
        try? FileManager.default.createDirectory(
            atPath: folder, withIntermediateDirectories: true,
            attributes: [.posixPermissions: 0o700])
        write(settings, joined(folder, "settings.json"))
        write(state, joined(folder, "state.json"))
    }

    private static func read<T: Decodable>(_ file: String) -> T? {
        guard let data = FileManager.default.contents(atPath: file) else { return nil }
        do {
            return try JSONDecoder().decode(T.self, from: data)
        } catch {
            // Keep what cannot be read: a person may have made a mistake in it while editing.
            let aside = file + ".broken"
            try? FileManager.default.removeItem(atPath: aside)
            try? FileManager.default.moveItem(atPath: file, toPath: aside)
            return nil
        }
    }

    private func write(_ value: some Encodable, _ file: String) {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys, .withoutEscapingSlashes]
        guard let data = try? encoder.encode(value) else { return }
        do {
            // Either the old file or the whole new one, never a half.
            try data.write(to: URL(fileURLWithPath: file), options: .atomic)
            try FileManager.default.setAttributes(
                [.posixPermissions: 0o600], ofItemAtPath: file)
        } catch {
            let message = "NativeCommander: \(file): \(error.localizedDescription)\n"
            FileHandle.standardError.write(Data(message.utf8))
        }
    }
}
