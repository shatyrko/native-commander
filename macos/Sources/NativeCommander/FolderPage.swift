import SwiftUI
import UniformTypeIdentifiers

/// What a folder says about itself: how much there is, what fills it, its largest and latest files, and its
/// README. A click on something goes there.
struct FolderPage: View {
    let model: FileInfoModel
    let file: FileFacts

    @Environment(\.colorScheme) private var scheme

    private static let mostParts = 8
    private static let mostFiles = 5
    /// The same above a README, whose beginning should be seen without scrolling.
    private static let fewParts = 5
    private static let fewFiles = 3
    /// From this width on the largest and the latest files stand side by side.
    private static let wide: CGFloat = 620

    private var facts: FolderFacts? { model.digest?.facts }
    private var readme: Readme? { model.brief?.readme }

    var body: some View {
        GeometryReader { room in
            ScrollView {
                VStack(alignment: .leading, spacing: 18) {
                    summary
                    if let facts, facts.bytes > 0 {
                        VStack(alignment: .leading, spacing: 8) {
                            bar(facts)
                            legend(facts)
                        }
                        parts(facts)
                        files(facts, isBeside: room.size.width >= Self.wide)
                    }
                    if let readme {
                        Divider()
                        Button(readme.name) { go(readme.name) }
                            .buttonStyle(.plain).foregroundStyle(.secondary).font(.callout)
                        ReadmeView(readme: readme, wanted: model.onWanted)
                    }
                }
                .padding(16)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
        }
    }

    private func go(_ below: String) { model.onWanted(joined(file.path, below)) }

    // MARK: How much there is

    private var summary: some View {
        let words = Self.words(facts, model.brief)
        return HStack(alignment: .firstTextBaseline, spacing: 8) {
            if !words.size.isEmpty { Text(words.size).font(.title2.weight(.semibold)) }
            Text(words.what).foregroundStyle(.secondary)
            Spacer()
            if model.digest?.isLeftOut == true {
                Button("Count What Is in It") { model.countAnyway() }.controlSize(.small)
            } else {
                Text(words.note).foregroundStyle(.secondary)
            }
        }
        .monospacedDigit()
    }

    /// "93 KB", "5 files in 3 folders" and what else there is to say. Without a counting only what lies
    /// directly in the folder is known.
    static func words(_ facts: FolderFacts?, _ brief: FolderBrief?) -> (size: String, what: String, note: String) {
        guard let facts else {
            guard let brief else { return ("", "", "") }
            let (folders, files) = (Texts.folders(brief.folders), Texts.files(brief.files))
            return switch (brief.folders, brief.files) {
            case (0, 0): ("", "This folder is empty", "")
            case (0, _): ("", files, "")
            case (_, 0): ("", folders, "")
            default: ("", "\(folders) and \(files)", "")
            }
        }
        let folders = Texts.folders(facts.folders)
        let what =
            facts.files > 0
            ? facts.folders == 0 ? Texts.files(facts.files) : "\(Texts.files(facts.files)) in \(folders)"
            : facts.isRunning ? "" : facts.folders == 0 ? "This folder is empty" : "No files, only \(folders)"
        let note =
            facts.isRunning
            ? "Counting…"
            : facts.unreadable > 0
                ? "\(Texts.count(facts.unreadable)) could not be read"
                : facts.otherDisks == 0
                    ? "" : facts.otherDisks == 1 ? "without another disk" : "without other disks"
        return (facts.files > 0 ? Texts.size(facts.bytes) : "", what, note)
    }

    // MARK: What it consists of

    private func bar(_ facts: FolderFacts) -> some View {
        GeometryReader { room in
            let kinds = Self.kinds(facts)
            let free = room.size.width - CGFloat(max(0, kinds.count - 1)) * 2
            HStack(spacing: 2) {
                ForEach(kinds, id: \.self) { kind in
                    let share = CGFloat(facts.classes[kind]?.bytes ?? 0) / CGFloat(facts.bytes)
                    kind.color(isDark: scheme == .dark).frame(width: max(2, free * share))
                }
            }
            .frame(width: room.size.width, alignment: .leading)
        }
        .frame(height: 12)
        .clipShape(RoundedRectangle(cornerRadius: 4))
        .accessibilityHidden(true)
    }

    private func legend(_ facts: FolderFacts) -> some View {
        Flow(spacing: 14, lineSpacing: 4) {
            ForEach(Self.kinds(facts), id: \.self) { kind in
                HStack(spacing: 5) {
                    RoundedRectangle(cornerRadius: 2).fill(kind.color(isDark: scheme == .dark))
                        .frame(width: 9, height: 9)
                    Text(kind.title)
                    Text(Texts.size(facts.classes[kind]?.bytes ?? 0)).foregroundStyle(.secondary)
                }
                .fixedSize()
            }
        }
        .font(.callout)
    }

    static func kinds(_ facts: FolderFacts) -> [FolderFacts.Class] {
        FolderFacts.Class.allCases.filter { facts.classes[$0]?.bytes ?? 0 > 0 }
    }

    // MARK: What is in it

    private func parts(_ facts: FolderFacts) -> some View {
        let shown = facts.parts.prefix(readme == nil ? Self.mostParts : Self.fewParts)
        let things = (model.brief?.folders ?? 0) + (model.brief?.files ?? 0)
        let rest = things - shown.count
        let bytes = shown.reduce(0) { $0 + $1.sum.bytes }
        return VStack(spacing: 0) {
            ForEach(shown, id: \.below) { entry in
                Row { go(entry.below) } content: {
                    icon(entry.below, isFolder: entry.isFolder)
                    Text(entry.below).lineLimit(1).truncationMode(.middle)
                    Spacer(minLength: 12)
                    share(entry.sum.bytes, of: facts.bytes)
                }
            }
            if rest > 0, facts.parts.count > shown.count {
                Row(action: nil) {
                    Image(systemName: "ellipsis").foregroundStyle(.secondary).frame(width: 16)
                    Text(rest == 1 ? "1 other" : "\(Texts.count(rest)) others").foregroundStyle(.secondary)
                    Spacer(minLength: 12)
                    share(facts.bytes > bytes ? facts.bytes - bytes : 0, of: facts.bytes)
                }
            }
        }
    }

    private func share(_ bytes: UInt64, of all: UInt64) -> some View {
        let share = Double(bytes) / Double(max(1, all))
        return HStack(spacing: 10) {
            Capsule().fill(.quaternary).frame(width: 90, height: 5)
                .overlay(alignment: .leading) {
                    Capsule().fill(.secondary).frame(width: max(2, 90 * min(1, share)), height: 5)
                }
                .accessibilityHidden(true)
            Text(Texts.size(bytes)).foregroundStyle(.secondary).monospacedDigit()
                .frame(width: 72, alignment: .trailing)
        }
        .help(share > 0 && share < 0.01 ? "< 1 %" : "\(Int((share * 100).rounded())) %")
    }

    /// The largest files and those that were changed last.
    @ViewBuilder
    private func files(_ facts: FolderFacts, isBeside: Bool) -> some View {
        // Without folders inside, the largest files stand above already.
        let largest = facts.folders > 0 && facts.largest.count > 1 ? facts.largest : []
        let latest = facts.latest.count > 1 ? facts.latest : []
        let layout =
            isBeside
            ? AnyLayout(HStackLayout(alignment: .top, spacing: 20))
            : AnyLayout(VStackLayout(alignment: .leading, spacing: 18))
        if !largest.isEmpty || !latest.isEmpty {
            layout {
                if !largest.isEmpty {
                    section("Largest Files", largest) { Texts.size($0.sum.bytes) }
                }
                if !latest.isEmpty {
                    section("Changed Last", latest) {
                        $0.modified?.formatted(date: .abbreviated, time: .shortened) ?? ""
                    }
                }
            }
        }
    }

    private func section(
        _ title: String, _ files: [FolderFacts.Entry], value: @escaping (FolderFacts.Entry) -> String
    ) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(title).font(.headline).padding(.bottom, 2)
            ForEach(files.prefix(readme == nil ? Self.mostFiles : Self.fewFiles), id: \.below) { file in
                Row { go(file.below) } content: {
                    icon(file.below, isFolder: false)
                    VStack(alignment: .leading, spacing: 1) {
                        Text(nameOf(file.below)).lineLimit(1).truncationMode(.middle)
                        Text(file.below.contains("/") ? parentOf(file.below) : "directly in it")
                            .font(.caption).foregroundStyle(.secondary).lineLimit(1).truncationMode(.head)
                    }
                    Spacer(minLength: 12)
                    Text(value(file)).foregroundStyle(.secondary).monospacedDigit().font(.callout)
                }
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    private func icon(_ name: String, isFolder: Bool) -> some View {
        let type = UTType(filenameExtension: (name as NSString).pathExtension) ?? .data
        return Image(nsImage: NSWorkspace.shared.icon(for: isFolder ? .folder : type))
            .resizable().frame(width: 16, height: 16)
    }

    /// A line that can be clicked.
    private struct Row<Content: View>: View {
        let action: (() -> Void)?
        @ViewBuilder let content: () -> Content
        @State private var isHovered = false

        init(action: (() -> Void)?, @ViewBuilder content: @escaping () -> Content) {
            (self.action, self.content) = (action, content)
        }

        var body: some View {
            Button { action?() } label: {
                HStack(spacing: 8) { content() }
                    .padding(.horizontal, 6).padding(.vertical, 5)
                    .contentShape(Rectangle())
                    .background(
                        isHovered && action != nil ? AnyShapeStyle(.quaternary) : AnyShapeStyle(.clear),
                        in: RoundedRectangle(cornerRadius: 6))
            }
            .buttonStyle(.plain)
            .onHover { isHovered = $0 }
        }
    }
}

extension FolderFacts.Class {
    var title: String {
        switch self {
        case .pictures: "Pictures"
        case .video: "Video"
        case .audio: "Audio"
        case .documents: "Documents"
        case .code: "Code"
        case .archives: "Archives"
        case .programs: "Programs"
        case .other: "Other"
        }
    }

    /// Neighbours can be told apart also by people who do not see all colors.
    func color(isDark: Bool) -> Color {
        let rgb: (light: RGB, dark: RGB)? =
            switch self {
            case .pictures: (0x257de0, 0x338ced)
            case .video: (0xf47230, 0xe76624)
            case .audio: (0x00b894, 0x00a888)
            case .documents: (0xf2a600, 0xd28e05)
            case .code: (0xee7fac, 0xe24d8b)
            case .archives: (0x008a17, 0x0aac23)
            case .programs: (0x6a4ce2, 0x9887ef)
            case .other: nil
            }
        guard let rgb else { return .secondary.opacity(0.5) }
        return Color(nsColor: NSColor(rgb: isDark ? rgb.dark : rgb.light))
    }
}

/// Puts views next to each other like words, and goes on in the next line.
struct Flow: Layout {
    var spacing: CGFloat
    var lineSpacing: CGFloat

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
        let places = places(subviews, width: proposal.width ?? .infinity)
        return CGSize(width: places.width, height: places.height)
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        for (view, point) in zip(subviews, places(subviews, width: bounds.width).points) {
            view.place(at: CGPoint(x: bounds.minX + point.x, y: bounds.minY + point.y), proposal: .unspecified)
        }
    }

    private func places(_ views: Subviews, width: CGFloat) -> (points: [CGPoint], width: CGFloat, height: CGFloat) {
        var (points, left, top, line, widest): ([CGPoint], CGFloat, CGFloat, CGFloat, CGFloat) = ([], 0, 0, 0, 0)
        for view in views {
            let size = view.sizeThatFits(.unspecified)
            if left > 0, left + size.width > width {
                (left, top, line) = (0, top + line + lineSpacing, 0)
            }
            points.append(CGPoint(x: left, y: top))
            left += size.width
            widest = max(widest, left)
            left += spacing
            line = max(line, size.height)
        }
        return (points, widest, top + line)
    }
}
