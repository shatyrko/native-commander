import AppKit
import SwiftUI

extension Pane {
    /// More files leave no room below them.
    private static let mostFiles = 100

    /// The README of the folder, if it is small and has one.
    func lookForReadme() {
        guard isReadmeShown, !showsFound, archive.isEmpty, let listing = table.listing,
            listing.total <= Self.mostFiles,
            let id = Readme.names.lazy.compactMap({ listing.find($0) }).first,
            let file = listing.entry(id), !file.isFolderLike
        else {
            table.show(readme: nil)
            return
        }
        let folder = folder
        Task { [weak self] in
            let readme = await Paths.inBackground { Readme(file.name, at: joined(folder, file.name), in: folder) }
            guard let self, folder == self.folder, isReadmeShown, !showsFound, table.listing != nil else { return }
            table.show(readme: readme)
        }
    }
}

extension FileTable {
    func show(readme text: Readme?) {
        readme.show(text)
        placeReadme()
    }
}

/// The beginning of a README in pale ink. A click goes through it to the list.
final class PaleReadme: NSView {
    private(set) var text: Readme?
    private var host: NSHostingView<PaleReadmeText>?

    /// Longer lines are hard to read.
    private static let widest: CGFloat = 720
    private static let mostParts = 40

    var hasText: Bool { text != nil }

    override var isFlipped: Bool { true }
    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    func show(_ text: Readme?) {
        guard text != self.text else { return }
        self.text = text
        host?.removeFromSuperview()
        host = nil
        isHidden = true
    }

    /// Nothing is shown where it could not be read.
    func place(in room: NSRect) {
        isHidden = text == nil || room.height < 110 || room.width < 240
        guard !isHidden, let text else { return }
        frame = NSRect(x: room.minX, y: room.minY, width: min(room.width, Self.widest), height: room.height)
        if host == nil {
            let host = NSHostingView(
                rootView: PaleReadmeText(readme: Readme(text.name, Array(text.blocks.prefix(Self.mostParts)))))
            // Its size is the room, whatever stands in it.
            host.sizingOptions = []
            addSubview(host)
            self.host = host
        }
        host?.frame = bounds
    }
}

private struct PaleReadmeText: View {
    let readme: Readme

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Divider()
            ReadmeView(readme: readme, wanted: { _ in }).opacity(0.55)
        }
        .fixedSize(horizontal: false, vertical: true)
        .frame(maxWidth: .infinity, minHeight: 0, maxHeight: .infinity, alignment: .topLeading)
        .clipped()
        .mask {
            // It goes on, so its end fades away.
            VStack(spacing: 0) {
                Color.black
                LinearGradient(colors: [.black, .clear], startPoint: .top, endPoint: .bottom).frame(height: 48)
            }
        }
    }
}
