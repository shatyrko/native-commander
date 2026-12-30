import AppKit
import ImageIO
import UniformTypeIdentifiers

/// Pictures that become files of another format, by the parts of macOS that other programs use for that, too.
enum PictureFiles {
    enum Format: String, Codable, CaseIterable, Sendable {
        case heic, webp, avif, png, jpeg, tiff, bmp, ico

        fileprivate var kind: String {
            switch self {
            case .heic: "public.heic"
            case .webp: "org.webmproject.webp"
            case .avif: "public.avif"
            case .png: "public.png"
            case .jpeg: "public.jpeg"
            case .tiff: "public.tiff"
            case .bmp: "com.microsoft.bmp"
            case .ico: "com.microsoft.ico"
            }
        }
        var title: String { self == .webp ? "WebP" : rawValue.uppercased() }
        /// With its dot.
        var ending: String { self == .jpeg ? ".jpg" : "." + rawValue }
        /// Whether a lower quality makes the file smaller.
        var hasQuality: Bool { [.heic, .webp, .avif, .jpeg].contains(self) }
        /// Otherwise they become white.
        fileprivate var hasClearParts: Bool { self != .jpeg && self != .bmp }
    }

    struct Order: Equatable, Sendable {
        var format = Format.jpeg
        /// From 1 to 100.
        var quality = 80
        /// The longer side, in dots. 0 keeps the size.
        var longest = 0
    }

    /// Upright, and in its full size. Nobody changes it after it was read.
    struct Picture: @unchecked Sendable {
        let image: CGImage
        /// When and with what it was taken.
        fileprivate let facts: [CFString: Any]
    }

    struct Problem: Error {
        let message: String
    }

    /// Those that this version of macOS can write.
    static let formats: [Format] = {
        let known = Set(CGImageDestinationCopyTypeIdentifiers() as? [String] ?? [])
        return Format.allCases.filter { known.contains($0.kind) }
    }()

    private static let readable = Set(CGImageSourceCopyTypeIdentifiers() as? [String] ?? [])

    /// By its name.
    static func isPicture(_ path: String) -> Bool {
        let ending = (path as NSString).pathExtension
        guard !ending.isEmpty, let kind = UTType(filenameExtension: ending) else { return false }
        return kind.conforms(to: .image) && readable.contains(kind.identifier)
    }

    /// Bytes. A picture in an archive has to be unpacked first.
    private static let mostUnpacked: UInt64 = 1 << 30
    /// The sizes that an icon can have.
    private static let iconSides = [256, 128, 64, 48, 32, 16]

    /// Slow.
    static func read(_ path: String, _ goOn: Archives.GoOn) throws(Problem) -> Picture {
        var place = path
        if Archives.isInside(path) {
            do {
                place = try Archives.takeOut(path, atMost: mostUnpacked, goOn)
            } catch {
                // Nothing to say if somebody has stopped it.
                let failure = error as? Archives.Failure
                throw Problem(message: failure?.isStopped == true ? "" : failure?.message ?? "")
            }
        }
        let source = CGImageSourceCreateWithURL(URL(fileURLWithPath: place) as CFURL, nil)
        guard let source, CGImageSourceGetCount(source) > 0 else {
            throw Problem(message: "This is no picture that macOS can read.")
        }
        // The first one is not always the best: an icon has several sizes.
        let index = CGImageSourceGetPrimaryImageIndex(source)
        let facts = CGImageSourceCopyPropertiesAtIndex(source, index, nil) as? [CFString: Any] ?? [:]
        let side = { (key: CFString) in (facts[key] as? NSNumber)?.intValue ?? 0 }
        let longest = max(side(kCGImagePropertyPixelWidth), side(kCGImagePropertyPixelHeight), 1)
        let options: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            // Upright, however the camera was held.
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceThumbnailMaxPixelSize: longest,
        ]
        let image =
            side(kCGImagePropertyOrientation) > 1
            ? CGImageSourceCreateThumbnailAtIndex(source, index, options as CFDictionary)
            : CGImageSourceCreateImageAtIndex(source, index, nil)
        guard let image else { throw Problem(message: "The picture is damaged.") }
        var kept: [CFString: Any] = [:]
        kept[kCGImagePropertyExifDictionary] = facts[kCGImagePropertyExifDictionary]
        kept[kCGImagePropertyGPSDictionary] = facts[kCGImagePropertyGPSDictionary]
        kept[kCGImagePropertyIPTCDictionary] = facts[kCGImagePropertyIPTCDictionary]
        if var camera = facts[kCGImagePropertyTIFFDictionary] as? [CFString: Any] {
            camera[kCGImagePropertyTIFFOrientation] = nil
            kept[kCGImagePropertyTIFFDictionary] = camera
        }
        return Picture(image: image, facts: kept)
    }

    /// The contents of the new file. Slow.
    static func write(_ picture: Picture, _ order: Order) throws(Problem) -> Data {
        var image = picture.image
        if order.format == .ico {
            let longest = max(image.width, image.height)
            let side = iconSides.first { $0 <= longest && (order.longest == 0 || $0 <= order.longest) } ?? 16
            image = try drawn(image, side, side, isSolid: false)
        } else {
            // A small picture never becomes larger.
            let longest = max(image.width, image.height)
            let share = order.longest > 0 ? min(1, Double(order.longest) / Double(longest)) : 1
            let isSolid = !order.format.hasClearParts && hasClearParts(image)
            if share < 1 || isSolid {
                let sides = [image.width, image.height].map { max(1, Int((Double($0) * share).rounded())) }
                image = try drawn(image, sides[0], sides[1], isSolid: isSolid)
            }
        }
        let data = NSMutableData()
        guard let file = CGImageDestinationCreateWithData(data, order.format.kind as CFString, 1, nil) else {
            throw Problem(message: "macOS cannot write this format.")
        }
        var facts = order.format == .ico ? [:] : picture.facts
        if order.format.hasQuality {
            facts[kCGImageDestinationLossyCompressionQuality] = Double(order.quality) / 100
        }
        if order.format == .tiff {
            // Without a loss.
            var camera = facts[kCGImagePropertyTIFFDictionary] as? [CFString: Any] ?? [:]
            camera[kCGImagePropertyTIFFCompression] = 5
            facts[kCGImagePropertyTIFFDictionary] = camera
        }
        CGImageDestinationAddImage(file, image, facts as CFDictionary)
        guard CGImageDestinationFinalize(file) else {
            throw Problem(message: "The picture could not be written in this format.")
        }
        return data as Data
    }

    private static func hasClearParts(_ image: CGImage) -> Bool {
        ![.none, .noneSkipFirst, .noneSkipLast].contains(image.alphaInfo)
    }

    /// Fitted into these sides, on white or on nothing.
    private static func drawn(_ image: CGImage, _ width: Int, _ height: Int, isSolid: Bool) throws(Problem)
        -> CGImage
    {
        // The colors of the picture, as long as somebody can draw in them.
        let own = image.colorSpace.flatMap { $0.model == .rgb && $0.supportsOutput ? $0 : nil }
        let info = isSolid ? CGImageAlphaInfo.noneSkipLast : .premultipliedLast
        guard let space = own ?? CGColorSpace(name: CGColorSpace.sRGB),
            let context = CGContext(
                data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0, space: space,
                bitmapInfo: info.rawValue)
        else { throw Problem(message: "The picture is too large.") }
        let all = CGRect(x: 0, y: 0, width: width, height: height)
        if isSolid {
            context.setFillColor(CGColor(gray: 1, alpha: 1))
            context.fill(all)
        }
        context.interpolationQuality = .high
        let share = min(all.width / CGFloat(image.width), all.height / CGFloat(image.height))
        // A picture that keeps its sides fills everything, whatever the rounding says.
        let isWhole = abs(all.width * CGFloat(image.height) - all.height * CGFloat(image.width))
            < CGFloat(max(image.width, image.height))
        let size = CGSize(width: CGFloat(image.width) * share, height: CGFloat(image.height) * share)
        context.draw(
            image,
            in: isWhole
                ? all
                : CGRect(
                    x: (all.width - size.width) / 2, y: (all.height - size.height) / 2, width: size.width,
                    height: size.height))
        guard let new = context.makeImage() else { throw Problem(message: "The picture is too large.") }
        return new
    }
}
