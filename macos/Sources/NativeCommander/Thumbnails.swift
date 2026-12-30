import AppKit
import QuickLookThumbnailing

/// Pictures of what is in files, made by the system. What was asked for last is on the screen, so it comes
/// first, and what was scrolled away is forgotten when much is waiting.
@MainActor
final class Thumbnails {
    struct Wish: Sendable {
        let path: String
        /// With another size or date it is another picture.
        let stamp: String
        /// The longest side in points.
        let side: Int
        let scale: CGFloat
        /// It is in an archive and has to be taken out first.
        var isPacked = false
    }

    struct Picture {
        let image: NSImage
        /// A picture of the contents, and not only the icon of the file.
        let isContents: Bool
    }

    var onArrival: () -> Void = {}
    var isFetching: Bool { running > 0 }

    private final class Kept {
        let stamp: String
        let side: Int
        let picture: Picture?

        init(_ wish: Wish, _ picture: Picture?) {
            (stamp, side, self.picture) = (wish.stamp, wish.side, picture)
        }
    }

    private struct Made: @unchecked Sendable {
        var image: CGImage?
        var isContents = false
    }

    private let kept = NSCache<NSString, Kept>()
    private var wanted: [Wish] = []
    private var isWanted: Set<String> = []
    private var running = 0

    private static let mostWanted = 300
    private static let mostRunning = 6
    /// Bytes of a file in an archive that is unpacked for its picture.
    private nonisolated static let mostUnpacked: UInt64 = 64 << 20
    /// Between these sizes a picture is only made smaller, so that zooming does not make it again and again.
    private static let sides = [32, 64, 96, 128, 192, 256, 384]

    init() {
        kept.totalCostLimit = 256 << 20
    }

    static func side(for size: CGFloat) -> Int {
        sides.first { CGFloat($0) >= size } ?? sides[sides.count - 1]
    }

    /// The picture, or an older one until the right one is made, or nothing.
    func find(_ wish: Wish) -> Picture? {
        let known = kept.object(forKey: wish.path as NSString)
        if known?.stamp != wish.stamp || known?.side ?? 0 < wish.side { want(wish) }
        return known?.picture
    }

    private func want(_ wish: Wish) {
        guard isWanted.insert(wish.path).inserted else { return }
        wanted.append(wish)
        if wanted.count > Self.mostWanted { isWanted.remove(wanted.removeFirst().path) }
        goOn()
    }

    private func goOn() {
        while running < Self.mostRunning, let wish = wanted.popLast() {
            running += 1
            Task { [weak self] in
                let made = await Self.make(wish)
                guard let self else { return }
                running -= 1
                isWanted.remove(wish.path)
                let picture = made.image.map { image in
                    Picture(
                        image: NSImage(
                            cgImage: image,
                            size: NSSize(
                                width: CGFloat(image.width) / wish.scale,
                                height: CGFloat(image.height) / wish.scale)),
                        isContents: made.isContents)
                }
                let cost = made.image.map { $0.bytesPerRow * $0.height } ?? 1
                kept.setObject(Kept(wish, picture), forKey: wish.path as NSString, cost: cost)
                if picture != nil { onArrival() }
                goOn()
            }
        }
    }

    /// What could not be read before can perhaps be read now: an archive got its password.
    func tryAgain() { kept.removeAllObjects() }

    private nonisolated static func make(_ wish: Wish) async -> Made {
        guard wish.isPacked else { return await make(wish, from: wish.path) }
        let copy = await Paths.inBackground {
            try? Archives.takeOutForMyself(wish.path, atMost: mostUnpacked)
        }
        guard let copy else { return Made() }
        defer { try? FileManager.default.removeItem(atPath: copy) }
        return await make(wish, from: copy)
    }

    private nonisolated static func make(_ wish: Wish, from file: String) async -> Made {
        await withCheckedContinuation { continuation in
            let request = QLThumbnailGenerator.Request(
                fileAt: URL(fileURLWithPath: file),
                size: CGSize(width: wish.side, height: wish.side), scale: wish.scale,
                representationTypes: .all)
            QLThumbnailGenerator.shared.generateBestRepresentation(for: request) {
                @Sendable representation, _ in
                continuation.resume(
                    returning: Made(
                        image: representation?.cgImage, isContents: representation?.type == .thumbnail))
            }
        }
    }
}
