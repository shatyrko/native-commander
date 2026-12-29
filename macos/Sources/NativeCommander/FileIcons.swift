import AppKit
import UniformTypeIdentifiers

/// Icons of the system, chosen by the name alone: the file is never opened.
///
/// The first request for an icon can take the system a long time: after a restart its icon service was
/// seen to answer only after a minute. So icons are fetched in the background. Until one is there,
/// its rows show the icon of a plain file, or none.
@MainActor
final class FileIcons {
    /// Called when an icon has arrived that rows have already asked for.
    var onArrival: () -> Void = {}

    /// Whether the icon service of the system has answered, so that asking it does not block.
    var isServiceReady: Bool { !ready.isEmpty }
    /// Whether icons are still on their way.
    var isFetching: Bool { pending > 0 }

    private var pending = 0
    private var ready: [UTType: NSImage] = [:]
    private var requested: Set<UTType> = []
    private var typeOfExtension: [String: UTType] = [:]

    private nonisolated static let queue = DispatchQueue(label: "icons", qos: .userInitiated)

    init() {
        for type in [UTType.folder, .data, .symbolicLink] {
            request(type)
        }
    }

    func icon(for row: FileRow) -> NSImage? {
        let type = type(of: row)
        if let icon = ready[type] { return icon }
        request(type)
        return type == .folder ? nil : ready[.data]
    }

    private func type(of row: FileRow) -> UTType {
        if row.isFolderLike { return .folder }
        if row.kind == .link || row.kind == .brokenLink { return .symbolicLink }
        guard let text = row.fileExtension else { return .data }
        if let known = typeOfExtension[text] { return known }
        // For an extension that nobody knows the system invents a type; it has no icon of its own.
        let found = UTType(filenameExtension: text)
        let type = found.map { $0.isDynamic ? .data : $0 } ?? .data
        typeOfExtension[text] = type
        return type
    }

    private func request(_ type: UTType) {
        guard requested.insert(type).inserted else { return }
        pending += 1
        Task { [weak self] in
            let picture = await Self.fetch(type)
            guard let self else { return }
            pending -= 1
            guard let image = picture.image else { return }
            ready[type] = NSImage(cgImage: image, size: NSSize(width: 16, height: 16))
            onArrival()
        }
    }

    private nonisolated static func fetch(_ type: UTType) async -> Picture {
        await withCheckedContinuation { continuation in
            queue.async {
                continuation.resume(returning: Picture(of: type))
            }
        }
    }

    /// An icon as finished pixels. An `NSImage` of the system would be painted only when it is drawn,
    /// which is on the main thread.
    private struct Picture: @unchecked Sendable {
        let image: CGImage?

        init(of type: UTType) {
            // 16 points on a Retina screen.
            var size = NSRect(x: 0, y: 0, width: 32, height: 32)
            image = NSWorkspace.shared.icon(for: type)
                .cgImage(forProposedRect: &size, context: nil, hints: nil)
        }
    }
}
