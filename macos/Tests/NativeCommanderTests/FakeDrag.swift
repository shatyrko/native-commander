import AppKit

@testable import NativeCommander

/// Files that are dragged over a view, as macOS would tell it.
@MainActor
final class FakeDrag: NSObject, @preconcurrency NSDraggingInfo {
    private static var last = 0

    let draggingPasteboard = NSPasteboard.withUniqueName()
    let draggingSequenceNumber: Int
    let draggingLocation: NSPoint
    let draggingDestinationWindow: NSWindow?
    var draggingSourceOperationMask: NSDragOperation = [.copy, .move, .generic, .link]
    var draggingSource: Any?
    var draggingFormation = NSDraggingFormation.default
    var animatesToDestination = false
    var numberOfValidItemsForDrop: Int
    let springLoadingHighlight = NSSpringLoadingHighlight.none

    init(_ paths: [String], over view: NSView, at point: NSPoint, fromShelf: Bool = false) {
        Self.last += 1
        draggingSequenceNumber = Self.last
        draggingDestinationWindow = view.window
        draggingLocation = view.convert(point, to: nil)
        numberOfValidItemsForDrop = paths.count
        super.init()
        draggingPasteboard.clearContents()
        draggingPasteboard.writeObjects(
            paths.map { path -> any NSPasteboardWriting in
                fromShelf ? ShelfView.dragged(path) : NSURL(fileURLWithPath: path)
            })
    }

    func end() { draggingPasteboard.releaseGlobally() }

    var draggedImageLocation: NSPoint { draggingLocation }
    var draggedImage: NSImage? { nil }
    func namesOfPromisedFilesDropped(atDestination dropDestination: URL) -> [String]? { nil }
    func slideDraggedImage(to screenPoint: NSPoint) {}
    func resetSpringLoading() {}
    func enumerateDraggingItems(
        options: NSDraggingItemEnumerationOptions, for view: NSView?, classes: [AnyClass],
        searchOptions: [NSPasteboard.ReadingOptionKey: Any],
        using block: (NSDraggingItem, Int, UnsafeMutablePointer<ObjCBool>) -> Void
    ) {}
}
