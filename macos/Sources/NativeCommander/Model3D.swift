import AppKit
import CNativeCommander
import SwiftUI

/// Is asked by the core again and again while it reads a model.
private func modelGoesOn(_ context: UnsafeMutableRawPointer?) -> Bool {
    guard let context else { return true }
    return Unmanaged<Archives.GoOn>.fromOpaque(context).takeUnretainedValue().goesOn
}

/// A thing in three dimensions out of a file. It never changes after it was read.
final class Model3D: @unchecked Sendable, Equatable {
    private let raw: OpaquePointer
    let triangles: Int

    private init(_ raw: OpaquePointer) {
        self.raw = raw
        triangles = nc_model_triangles(raw, nil)
    }
    deinit { nc_model_free(raw) }

    static func == (one: Model3D, other: Model3D) -> Bool { one === other }

    /// Whether this is a file that macOS itself cannot show. Does not ask the disk.
    static func isName(_ path: String) -> Bool {
        let bytes = Array(path.utf8)
        return ["glb", "gltf"].contains(nameParts(nameOf(path)).ending.lowercased())
            && nc_model_is_name(bytes, bytes.count)
    }

    static func open(_ path: String, _ goOn: Archives.GoOn) -> Model3D? {
        let bytes = Array(path.utf8)
        var error = NcError()
        let raw = withExtendedLifetime(goOn) {
            nc_model_open(bytes, bytes.count, modelGoesOn, Unmanaged.passUnretained(goOn).toOpaque(), &error)
        }
        return raw.map(Model3D.init)
    }

    /// A little from the side and from above, where the shape of a thing is seen best.
    static var usual: NcView {
        // A dark thing would have no shape, so it is always rather light.
        NcView(turn: 0.6, tilt: 0.42, zoom: 1, shift_x: 0, shift_y: 0, color: 0xffa9_bccf, is_fine: true)
    }

    func drawn(_ view: NcView, width: Int, height: Int) -> CGImage? {
        guard width > 0, height > 0 else { return nil }
        var (points, view) = ([UInt32](repeating: 0, count: width * height), view)
        nc_model_draw(raw, &view, &points, width, height)
        let data = points.withUnsafeBytes { Data($0) }
        let order = CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.premultipliedFirst.rawValue
        guard let provider = CGDataProvider(data: data as CFData),
            let space = CGColorSpace(name: CGColorSpace.sRGB)
        else { return nil }
        return CGImage(
            width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: width * 4,
            space: space, bitmapInfo: CGBitmapInfo(rawValue: order), provider: provider, decode: nil,
            shouldInterpolate: true, intent: .defaultIntent)
    }
}

/// A model that can be turned: with the mouse, and with Shift it moves. Scrolling and pinching make it larger, and a
/// double click shows it as in the beginning.
final class ModelSurface: NSView {
    var model: Model3D? {
        didSet { if model != oldValue { reset() } }
    }
    private(set) var looks = Model3D.usual
    private var picture: CGImage?
    private var rest: Task<Void, Never>?

    override init(frame: NSRect) {
        super.init(frame: frame)
        setAccessibilityElement(true)
        setAccessibilityRole(.image)
        setAccessibilityLabel("Model in 3D")
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("made in code")
    }

    override var isFlipped: Bool { true }
    override var mouseDownCanMoveWindow: Bool { false }

    private func reset() {
        rest?.cancel()
        looks = Model3D.usual
        picture = nil
        needsDisplay = true
    }

    /// Smooth edges take longer, so they come when it stands still.
    private func changeLooks() {
        looks.is_fine = false
        picture = nil
        needsDisplay = true
        rest?.cancel()
        rest = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(120))
            guard !Task.isCancelled, let self else { return }
            looks.is_fine = true
            picture = nil
            needsDisplay = true
        }
    }

    func zoom(_ factor: CGFloat) {
        looks.zoom = min(max(looks.zoom * Float(factor), 0.2), 60)
        changeLooks()
    }

    /// By parts of a whole circle.
    func turn(across: CGFloat, along: CGFloat) {
        looks.turn = remainderf(looks.turn - Float(across) * 2 * .pi, 2 * .pi)
        // Nobody finds the way back from behind the pole.
        looks.tilt = min(max(looks.tilt + Float(along) * 2 * .pi, -.pi / 2), .pi / 2)
        changeLooks()
    }

    override func draw(_ dirtyRect: NSRect) {
        let size = convertToBacking(bounds).size
        let (width, height) = (Int(size.width), Int(size.height))
        if picture?.width != width || picture?.height != height {
            picture = model?.drawn(looks, width: width, height: height)
        }
        guard let picture, let context = NSGraphicsContext.current?.cgContext else { return }
        context.saveGState()
        // Pictures begin at the bottom.
        context.translateBy(x: 0, y: bounds.height)
        context.scaleBy(x: 1, y: -1)
        context.draw(picture, in: bounds)
        context.restoreGState()
    }

    override func viewDidChangeBackingProperties() {
        super.viewDidChangeBackingProperties()
        needsDisplay = true
    }

    override func mouseDown(with event: NSEvent) { if event.clickCount == 2 { reset() } }

    override func mouseDragged(with event: NSEvent) {
        let side = max(1, min(bounds.width, bounds.height))
        if event.modifierFlags.contains(.shift) {
            looks.shift_x = min(max(looks.shift_x + Float(event.deltaX / side), -20), 20)
            looks.shift_y = min(max(looks.shift_y + Float(event.deltaY / side), -20), 20)
            changeLooks()
        } else {
            turn(across: event.deltaX / side / 2, along: event.deltaY / side / 2)
        }
    }

    override func scrollWheel(with event: NSEvent) {
        let steps = event.hasPreciseScrollingDeltas ? event.scrollingDeltaY / 60 : event.scrollingDeltaY
        if steps != 0 { zoom(pow(1.2, steps)) }
    }

    override func magnify(with event: NSEvent) { zoom(1 + event.magnification) }
}

struct ModelView: NSViewRepresentable {
    let model: Model3D

    func makeNSView(context: Context) -> ModelSurface { ModelSurface() }
    func updateNSView(_ view: ModelSurface, context: Context) { view.model = model }
}
