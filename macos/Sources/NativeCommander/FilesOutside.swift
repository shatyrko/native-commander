import AppKit
import UniformTypeIdentifiers

/// Files from archives on their way to another program, by dragging or over the clipboard. Such a program
/// can only read what is on the disk, so it gets copies, and those are made when it asks for them. This
/// program itself sees the paths in the archive.
enum FilesOutside {
    /// The path of something in an archive, for this program only.
    static let type = NSPasteboard.PasteboardType("network.native-commander.packed")
    /// More than this nobody wants to wait for.
    static let largest: UInt64 = 2 << 30

    /// Why the other program gets nothing.
    @MainActor static var onRefusal: (Archives.Failure) -> Void = { _ in }

    static func say(_ error: any Error) {
        guard let failure = error as? Archives.Failure, !failure.isStopped else { return }
        Task { @MainActor in onRefusal(failure) }
    }

    /// The paths on a pasteboard, in archives or not. Nothing is unpacked for this.
    @MainActor
    static func paths(on board: NSPasteboard) -> [String] {
        if arePacked(on: board) {
            return (board.pasteboardItems ?? []).compactMap { item in
                item.string(forType: type)
                    ?? item.string(forType: .fileURL).flatMap(URL.init(string:)).map(Paths.of)
            }
        }
        let urls = board.readObjects(forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true])
        return (urls as? [URL] ?? []).map(Paths.of)
    }

    @MainActor
    static func arePacked(on board: NSPasteboard) -> Bool {
        board.availableType(from: [type]) != nil
    }
}

/// Something that is dragged out of an archive: the other program says where it wants it.
final class PackedPromise: NSFilePromiseProvider {
    private let path: String
    private let work: Work

    @MainActor
    init(path: String, isFolder: Bool) {
        self.path = path
        work = Work(path: path)
        super.init()
        let kind = isFolder ? UTType.folder : UTType(filenameExtension: (path as NSString).pathExtension)
        fileType = (kind ?? .data).identifier
        delegate = work
        // The delegate is weak, and it has to live as long as somebody may ask for the file.
        userInfo = work
    }

    override func writableTypes(for pasteboard: NSPasteboard) -> [NSPasteboard.PasteboardType] {
        [FilesOutside.type] + super.writableTypes(for: pasteboard)
    }

    override func writingOptions(
        forType type: NSPasteboard.PasteboardType, pasteboard: NSPasteboard
    ) -> NSPasteboard.WritingOptions {
        type == FilesOutside.type ? [] : super.writingOptions(forType: type, pasteboard: pasteboard)
    }

    override func pasteboardPropertyList(forType type: NSPasteboard.PasteboardType) -> Any? {
        type == FilesOutside.type ? path : super.pasteboardPropertyList(forType: type)
    }

    private final class Work: NSObject, NSFilePromiseProviderDelegate, Sendable {
        private let path: String
        private let queue = OperationQueue()

        init(path: String) { self.path = path }

        func filePromiseProvider(_ provider: NSFilePromiseProvider, fileNameForType type: String) -> String {
            nameOf(path)
        }

        func operationQueue(for provider: NSFilePromiseProvider) -> OperationQueue { queue }

        func filePromiseProvider(
            _ provider: NSFilePromiseProvider, writePromiseTo url: URL,
            completionHandler: @escaping ((any Error)?) -> Void
        ) {
            do {
                try Archives.giveOut([path], atMost: .max)
                guard let place = Archives.placesOutside([path]).first else {
                    throw CocoaError(.fileNoSuchFile)
                }
                // On the same disk this takes no room.
                try FileManager.default.copyItem(at: URL(fileURLWithPath: place), to: url)
                completionHandler(nil)
            } catch {
                FilesOutside.say(error)
                completionHandler(error)
            }
        }
    }
}

/// Files from archives on the clipboard. All are unpacked together when the first one is asked for.
final class PackedOnClipboard: NSObject, NSPasteboardItemDataProvider {
    private let paths: [String]
    private let places: [String]
    private var isThere: Bool?

    init(_ paths: [String]) {
        self.paths = paths
        places = Archives.placesOutside(paths)
    }

    func items() -> [NSPasteboardItem] {
        paths.map { path in
            let item = NSPasteboardItem()
            item.setString(path, forType: FilesOutside.type)
            item.setDataProvider(self, forTypes: [.fileURL])
            return item
        }
    }

    func pasteboard(
        _ pasteboard: NSPasteboard?, item: NSPasteboardItem, provideDataForType type: NSPasteboard.PasteboardType
    ) {
        guard type == .fileURL, let path = item.string(forType: FilesOutside.type),
            let index = paths.firstIndex(of: path), places.indices.contains(index)
        else { return }
        if isThere == nil {
            do {
                // The other program waits for this, and it has no endless patience.
                try Archives.giveOut(paths, atMost: FilesOutside.largest, Archives.GoOn(atMost: 20))
                Archives.leaveCopies()
                isThere = true
            } catch {
                FilesOutside.say(error)
                isThere = false
            }
        }
        if isThere == true {
            item.setString(URL(fileURLWithPath: places[index]).absoluteString, forType: .fileURL)
        }
    }
}
