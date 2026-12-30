import AppKit
import SwiftUI

/// All pages of one or several PDF files, as somebody wants to have them. They can be moved, turned and left
/// out; nothing happens to the files.
@MainActor
@Observable
final class PagesModel {
    struct Page: Equatable, Sendable {
        let file: Int
        let page: Int
        /// Below the picture, counted from 0 through all files.
        let number: Int
        /// Quarters to the right.
        var turns = 0
        var isIn = true
    }

    let files: [PdfFile]
    private(set) var pages: [Page]
    /// Places in the list, not the numbers of the pages.
    private(set) var chosen: Set<Int> = [0]
    private(set) var size = 1
    private var before: [[Page]] = []
    @ObservationIgnored let painter: PagePainter
    @ObservationIgnored var onChange: @MainActor () -> Void = {}

    /// The longer side of a page, in points.
    private static let sides: [CGFloat] = [84, 128, 200, 320]
    private static let mostBefore = 100

    init(_ files: [PdfFile]) {
        self.files = files
        painter = PagePainter(files)
        var pages: [Page] = []
        for (index, file) in files.enumerated() {
            for page in 0..<file.pageCount {
                pages.append(Page(file: index, page: page, number: pages.count))
            }
        }
        self.pages = pages
    }

    var side: CGFloat { Self.sides[size] }
    var canUndo: Bool { !before.isEmpty }
    /// The numbers of those that are not left out, in their order.
    var numbersIn: [Int] { pages.filter(\.isIn).map(\.number) }

    func choose(_ places: Set<Int>) { if chosen != places { chosen = places } }
    func zoom(_ steps: Int) { size = min(max(size + steps, 0), Self.sides.count - 1) }

    /// Only these are in. If they are not in their usual order, they come first.
    func setNumbersIn(_ numbers: [Int]) {
        guard numbers != numbersIn else { return }
        // Another order than the usual one: those that somebody wrote down come first, the others follow. The
        // result depends only on the text, and not on what was there while it was written.
        let isUsual = numbers == numbers.sorted()
        let order = Dictionary(uniqueKeysWithValues: numbers.enumerated().map { ($0.element, $0.offset) })
        let place = { (page: Page) in
            isUsual ? page.number : order[page.number] ?? numbers.count + page.number
        }
        var new = pages.sorted { place($0) < place($1) }
        for index in new.indices { new[index].isIn = order[new[index].number] != nil }
        change(new)
    }

    // MARK: The chosen pages

    func turn(_ quarters: Int) {
        var new = pages
        for index in chosen { new[index].turns = (new[index].turns + quarters) & 3 }
        change(new)
    }

    /// If some are in, all go; only then a second time brings them back.
    func switchIn() {
        let anyIn = chosen.contains { pages[$0].isIn }
        var new = pages
        for index in chosen { new[index].isIn = !anyIn }
        change(new)
    }

    /// Puts the chosen pages together before the one that is here now.
    func place(before: Int) {
        let together = pages.indices.filter(chosen.contains).map { pages[$0] }
        let rest = pages.indices.filter { !chosen.contains($0) }
        let at = rest.filter { $0 < before }.count
        let others = rest.map { pages[$0] }
        change(Array(others[..<at]) + together + Array(others[at...]))
        chosen = Set(at..<at + together.count)
    }

    func move(_ by: Int) {
        guard let first = chosen.min() else { return }
        let rest = pages.indices.filter { !chosen.contains($0) }
        // Over as many pages that stay.
        let passed = max(0, min(rest.count, rest.filter { $0 < first }.count + by))
        place(before: passed == rest.count ? pages.count : rest[passed])
    }

    func undo() {
        guard let last = before.popLast() else { return }
        pages = last
        onChange()
    }

    private func change(_ new: [Page]) {
        guard new != pages else { return }
        before.append(pages)
        if before.count > Self.mostBefore { before.removeFirst() }
        pages = new
        onChange()
    }
}

/// Pictures of all pages, which can be dragged to another place.
struct PagesView: NSViewRepresentable {
    let model: PagesModel
    // So that a change of them is seen here.
    let pages: [PagesModel.Page]
    let chosen: Set<Int>
    let side: CGFloat

    init(_ model: PagesModel) {
        (self.model, pages, chosen, side) = (model, model.pages, model.chosen, model.side)
    }

    func makeCoordinator() -> PagesGrid { PagesGrid(model) }

    func makeNSView(context: Context) -> NSScrollView { context.coordinator.scrollView }

    func updateNSView(_ view: NSScrollView, context: Context) {
        context.coordinator.show(pages, chosen, side)
    }
}

@MainActor
final class PagesGrid: NSObject, NSCollectionViewDataSource, NSCollectionViewDelegate {
    private static let kind = NSPasteboard.PasteboardType("net.native-commander.page")
    private static let captionHeight: CGFloat = 18

    let scrollView = NSScrollView()
    let view = PagesCollection()
    private let model: PagesModel
    private let layout = NSCollectionViewFlowLayout()
    private var pages: [PagesModel.Page] = []
    private var side: CGFloat = 0
    /// By file and page. They stay as long as the window.
    private let drawn = NSCache<NSString, CGImage>()

    init(_ model: PagesModel) {
        self.model = model
        super.init()
        drawn.countLimit = 600
        layout.minimumInteritemSpacing = 6
        layout.minimumLineSpacing = 6
        layout.sectionInset = NSEdgeInsets(top: 8, left: 8, bottom: 8, right: 8)
        view.model = model
        view.collectionViewLayout = layout
        view.register(PageItem.self, forItemWithIdentifier: PageItem.identifier)
        view.register(
            GapView.self, forSupplementaryViewOfKind: NSCollectionView.elementKindInterItemGapIndicator,
            withIdentifier: GapView.identifier)
        view.isSelectable = true
        view.allowsMultipleSelection = true
        view.allowsEmptySelection = false
        view.backgroundColors = [.clear]
        view.dataSource = self
        view.delegate = self
        view.registerForDraggedTypes([Self.kind])
        view.setDraggingSourceOperationMask(.move, forLocal: true)
        view.setDraggingSourceOperationMask([], forLocal: false)
        view.setAccessibilityLabel("Pages")
        scrollView.documentView = view
        scrollView.hasVerticalScroller = true
        scrollView.autohidesScrollers = true
        scrollView.drawsBackground = false
        scrollView.borderType = .noBorder
    }

    func show(_ pages: [PagesModel.Page], _ chosen: Set<Int>, _ side: CGFloat) {
        if side != self.side {
            self.side = side
            let lines: CGFloat = model.files.count > 1 ? 2 : 1
            layout.itemSize = NSSize(width: side + 12, height: side + 14 + lines * Self.captionHeight)
            layout.invalidateLayout()
            self.pages = pages
            view.reloadData()
        } else if pages != self.pages {
            self.pages = pages
            view.reloadData()
        }
        let paths = Set(chosen.map { IndexPath(item: $0, section: 0) })
        if view.selectionIndexPaths != paths {
            view.selectionIndexPaths = paths
            view.scrollToItems(at: paths, scrollPosition: .nearestHorizontalEdge)
        }
    }

    // MARK: What is shown

    func collectionView(_ collectionView: NSCollectionView, numberOfItemsInSection section: Int) -> Int {
        pages.count
    }

    func collectionView(_ collectionView: NSCollectionView, itemForRepresentedObjectAt indexPath: IndexPath)
        -> NSCollectionViewItem
    {
        let item = collectionView.makeItem(withIdentifier: PageItem.identifier, for: indexPath)
        guard let item = item as? PageItem, pages.indices.contains(indexPath.item) else { return item }
        let page = pages[indexPath.item]
        item.show(page, file: model.files.count > 1 ? nameOf(model.files[page.file].path) : "", side: side)
        let key = "\(page.file) \(page.page) \(Int(side))" as NSString
        if let image = drawn.object(forKey: key) {
            item.picture = image
            return item
        }
        // The old size is better than nothing until the new one is there.
        item.picture = nil
        let (painter, dots) = (model.painter, side * (collectionView.window?.backingScaleFactor ?? 2))
        item.drawing = Task { [weak self, weak item] in
            guard let image = await painter.draw(page.file, page.page, side: dots)?.image else { return }
            self?.drawn.setObject(image, forKey: key)
            if !Task.isCancelled { item?.picture = image }
        }
        return item
    }

    func collectionView(
        _ collectionView: NSCollectionView,
        viewForSupplementaryElementOfKind kind: NSCollectionView.SupplementaryElementKind,
        at indexPath: IndexPath
    ) -> NSView {
        collectionView.makeSupplementaryView(
            ofKind: kind, withIdentifier: GapView.identifier, for: indexPath)
    }

    // MARK: Selecting and dragging

    func collectionView(_ collectionView: NSCollectionView, didSelectItemsAt indexPaths: Set<IndexPath>) {
        model.choose(Set(collectionView.selectionIndexPaths.map(\.item)))
    }

    func collectionView(_ collectionView: NSCollectionView, didDeselectItemsAt indexPaths: Set<IndexPath>) {
        model.choose(Set(collectionView.selectionIndexPaths.map(\.item)))
    }

    func collectionView(_ collectionView: NSCollectionView, pasteboardWriterForItemAt indexPath: IndexPath)
        -> (any NSPasteboardWriting)?
    {
        let item = NSPasteboardItem()
        item.setString(String(indexPath.item), forType: Self.kind)
        return item
    }

    func collectionView(
        _ collectionView: NSCollectionView, validateDrop draggingInfo: any NSDraggingInfo,
        proposedIndexPath proposedDropIndexPath: AutoreleasingUnsafeMutablePointer<NSIndexPath>,
        dropOperation proposedDropOperation: UnsafeMutablePointer<NSCollectionView.DropOperation>
    ) -> NSDragOperation {
        guard isOwn(draggingInfo) else { return [] }
        proposedDropOperation.pointee = .before
        return .move
    }

    func collectionView(
        _ collectionView: NSCollectionView, acceptDrop draggingInfo: any NSDraggingInfo,
        indexPath: IndexPath, dropOperation: NSCollectionView.DropOperation
    ) -> Bool {
        guard isOwn(draggingInfo) else { return false }
        model.place(before: indexPath.item)
        return true
    }

    private func isOwn(_ info: any NSDraggingInfo) -> Bool {
        (info.draggingSource as? NSCollectionView) === view
    }
}

/// Where dragged pages land.
private final class GapView: NSView, NSCollectionViewElement {
    static let identifier = NSUserInterfaceItemIdentifier("gap")

    override func draw(_ dirtyRect: NSRect) {
        NSColor.controlAccentColor.setFill()
        let line = NSRect(x: bounds.midX - 1.5, y: 0, width: 3, height: bounds.height)
        NSBezierPath(roundedRect: line, xRadius: 1.5, yRadius: 1.5).fill()
    }
}

final class PagesCollection: NSCollectionView {
    fileprivate weak var model: PagesModel?
    private static let keyR: UInt16 = 15

    override func keyDown(with event: NSEvent) {
        guard let model, let key = Key(event) else { return super.keyDown(with: event) }
        // The place of the R, because another alphabet has another letter there.
        if event.keyCode == Self.keyR, key.modifiers.isSubset(of: .shift) {
            return model.turn(key.modifiers.contains(.shift) ? -1 : 1)
        }
        switch key.text {
        case "space", "delete", "forwarddelete": model.switchIn()
        case "opt+left": model.move(-1)
        case "opt+right": model.move(1)
        // The sheet has buttons for these.
        case "return", "enter", "escape": nextResponder?.keyDown(with: event)
        default: super.keyDown(with: event)
        }
    }

    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        guard let model, window?.firstResponder === self, let key = Key(event) else {
            return super.performKeyEquivalent(with: event)
        }
        switch key.text {
        case "cmd+z": model.undo()
        case "cmd+=", "shift+cmd+=", "cmd++": model.zoom(1)
        case "cmd+-": model.zoom(-1)
        default: return super.performKeyEquivalent(with: event)
        }
        return true
    }
}

/// One page.
final class PageItem: NSCollectionViewItem {
    static let identifier = NSUserInterfaceItemIdentifier("page")
    private let page = PageCell()
    var drawing: Task<Void, Never>?

    var picture: CGImage? {
        get { page.picture }
        set { page.picture = newValue }
    }

    override func loadView() { view = page }

    override var isSelected: Bool { didSet { page.isChosen = isSelected } }

    override func prepareForReuse() {
        super.prepareForReuse()
        drawing?.cancel()
        drawing = nil
    }

    func show(_ page: PagesModel.Page, file: String, side: CGFloat) {
        self.page.show(page, file: file, side: side)
        self.page.isChosen = isSelected
    }
}

private final class PageCell: NSView {
    var picture: CGImage? { didSet { needsDisplay = true } }
    var isChosen = false { didSet { if isChosen != oldValue { needsDisplay = true } } }
    private var page: PagesModel.Page?
    private var file = ""
    private var side: CGFloat = 0

    override var isFlipped: Bool { true }

    func show(_ page: PagesModel.Page, file: String, side: CGFloat) {
        (self.page, self.file, self.side) = (page, file, side)
        needsDisplay = true
        setAccessibilityElement(true)
        setAccessibilityRole(.image)
        let state = (page.isIn ? "" : ", left out") + (page.turns == 0 ? "" : ", turned")
        setAccessibilityLabel("Page \(page.number + 1)\(state)")
    }

    override func draw(_ dirtyRect: NSRect) {
        guard let page, let context = NSGraphicsContext.current?.cgContext else { return }
        if isChosen {
            NSColor.controlAccentColor.withAlphaComponent(0.22).setFill()
            NSBezierPath(roundedRect: bounds, xRadius: 8, yRadius: 8).fill()
        }
        let area = CGRect(x: (bounds.width - side) / 2, y: 6, width: side, height: side)
        context.saveGState()
        context.setAlpha(page.isIn ? 1 : 0.25)
        context.translateBy(x: area.midX, y: area.midY)
        context.rotate(by: CGFloat(page.turns) * .pi / 2)
        // Pictures stand upright from the bottom.
        context.scaleBy(x: 1, y: -1)
        let size = picture.map { CGSize(width: $0.width, height: $0.height) } ?? CGSize(width: 3, height: 4)
        let scale = side / max(size.width, size.height)
        let paper = CGRect(
            x: -size.width * scale / 2, y: -size.height * scale / 2, width: size.width * scale,
            height: size.height * scale)
        context.setFillColor(.white)
        context.fill(paper)
        if let picture { context.draw(picture, in: paper) }
        context.setStrokeColor(NSColor.separatorColor.cgColor)
        context.stroke(paper.insetBy(dx: 0.5, dy: 0.5))
        context.restoreGState()
        write(String(page.number + 1), at: area.maxY + 3, isStrong: true)
        if !file.isEmpty { write(file, at: area.maxY + 20, isStrong: false) }
        guard !page.isIn else { return }
        NSColor.systemRed.setStroke()
        let cross = NSBezierPath()
        let half = min(side * 0.14, 24)
        cross.lineWidth = 3
        cross.lineCapStyle = .round
        cross.move(to: NSPoint(x: area.midX - half, y: area.midY - half))
        cross.line(to: NSPoint(x: area.midX + half, y: area.midY + half))
        cross.move(to: NSPoint(x: area.midX - half, y: area.midY + half))
        cross.line(to: NSPoint(x: area.midX + half, y: area.midY - half))
        cross.stroke()
    }

    private func write(_ text: String, at top: CGFloat, isStrong: Bool) {
        let style = NSMutableParagraphStyle()
        style.alignment = .center
        style.lineBreakMode = .byTruncatingMiddle
        (text as NSString).draw(
            in: NSRect(x: 4, y: top, width: bounds.width - 8, height: 16),
            withAttributes: [
                .font: NSFont.systemFont(ofSize: 11),
                .foregroundColor: isStrong ? NSColor.labelColor : NSColor.secondaryLabelColor,
                .paragraphStyle: style,
            ])
    }
}
