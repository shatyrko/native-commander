import AppKit
import UniformTypeIdentifiers

/// Icons of the system, chosen by the name alone: the file is never opened.
@MainActor
final class FileIcons {
    private let folder = FileIcons.icon(for: .folder)
    private let file = FileIcons.icon(for: .data)
    private let link = FileIcons.icon(for: .symbolicLink)
    private var byExtension: [String: NSImage] = [:]

    func icon(for row: FileRow) -> NSImage {
        if row.isFolderLike { return folder }
        if row.kind == .link || row.kind == .brokenLink { return link }
        guard let text = row.fileExtension else { return file }
        if let known = byExtension[text] { return known }
        let icon = UTType(filenameExtension: text).map(Self.icon(for:)) ?? file
        byExtension[text] = icon
        return icon
    }

    private static func icon(for type: UTType) -> NSImage {
        let icon = NSWorkspace.shared.icon(for: type)
        icon.size = NSSize(width: 16, height: 16)
        return icon
    }
}
