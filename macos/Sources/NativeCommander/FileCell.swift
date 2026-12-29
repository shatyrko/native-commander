import AppKit

/// One cell: a text, in the name column with an icon before it. The frames are set by hand, because
/// constraints for every visible cell would be solved again for every row that scrolls into view.
final class FileCell: NSTableCellView {
    private static let pictureSize: CGFloat = 16
    private static let gap: CGFloat = 6

    private let label = NSTextField(labelWithString: "")
    private let picture: NSImageView?
    private let labelHeight: CGFloat

    init(identifier: NSUserInterfaceItemIdentifier, hasPicture: Bool, alignment: NSTextAlignment) {
        picture = hasPicture ? NSImageView() : nil
        labelHeight = label.intrinsicContentSize.height
        super.init(frame: .zero)
        self.identifier = identifier
        label.alignment = alignment
        label.lineBreakMode = hasPicture ? .byTruncatingMiddle : .byTruncatingTail
        addSubview(label)
        textField = label
        if let picture {
            addSubview(picture)
            imageView = picture
        }
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("cells are made in code")
    }

    func show(_ text: String, dimmed: Bool, image: NSImage? = nil) {
        label.stringValue = text
        label.textColor = dimmed ? .secondaryLabelColor : .labelColor
        picture?.image = image
    }

    override func layout() {
        super.layout()
        var x: CGFloat = 0
        if let picture {
            let size = Self.pictureSize
            picture.frame = NSRect(x: 0, y: (bounds.height - size) / 2, width: size, height: size)
            x = size + Self.gap
        }
        label.frame = NSRect(
            x: x, y: ((bounds.height - labelHeight) / 2).rounded(),
            width: max(0, bounds.width - x), height: labelHeight)
    }
}
