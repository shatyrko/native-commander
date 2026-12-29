import AppKit

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    private let arguments: Arguments
    private let sinceStart: Stopwatch
    private var folders: [String]
    private var controller: MainWindowController?
    private var benchmark: Benchmark?

    init(arguments: Arguments, sinceStart: Stopwatch) {
        self.arguments = arguments
        self.sinceStart = sinceStart
        folders = arguments.folders
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        let store =
            arguments.mode == .window ? Store() : Store(folder: "/nonexistent", isTemporary: true)
        let controller = MainWindowController(store: store)
        self.controller = controller
        controller.showWindow(nil)
        NSApplication.shared.activate()

        switch arguments.mode {
        case .benchmark:
            let benchmark = Benchmark(
                controller: controller, arguments: arguments, sinceStart: sinceStart)
            self.benchmark = benchmark
            benchmark.start()
            return
        case .screenshot(let file):
            controller.onOpened = { [weak self] error in
                if let error { fail(error) }
                Task {
                    // The icon service of the system may not answer for minutes.
                    let waiting = Stopwatch()
                    repeat {
                        try? await Task.sleep(for: .milliseconds(500))
                    } while controller.icons.isFetching && waiting.milliseconds < 10_000
                    self?.saveScreenshot(to: file)
                }
            }
        case .window, .help:
            break
        }
        controller.start(folders: folders)
    }

    /// A folder that was dropped on the icon or passed by `open -a`. At the start of the app this comes
    /// before `applicationDidFinishLaunching`, when there is no window yet.
    func application(_ application: NSApplication, open urls: [URL]) {
        guard arguments.mode == .window, let url = urls.first(where: \.hasDirectoryPath) else {
            return
        }
        if let controller {
            controller.active.newTab(Paths.of(url))
        } else {
            folders = [Paths.of(url)]
        }
    }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        guard let controller, arguments.mode == .window else { return .terminateNow }
        guard controller.mayQuit() else { return .terminateCancel }
        controller.end()
        return .terminateNow
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }

    func applicationSupportsSecureRestorableState(_ app: NSApplication) -> Bool {
        true
    }

    /// The picture is drawn by the app itself, so it needs no permission to record the screen.
    private func saveScreenshot(to file: String) {
        // The content view with the title bar and the toolbar around it.
        guard let window = controller?.window, let view = window.contentView?.superview else {
            fail("there is no window")
        }
        window.layoutIfNeeded()
        window.displayIfNeeded()
        guard let picture = view.bitmapImageRepForCachingDisplay(in: view.bounds) else {
            fail("the picture could not be drawn")
        }
        view.cacheDisplay(in: view.bounds, to: picture)
        do {
            guard let png = picture.representation(using: .png, properties: [:]) else {
                fail("the picture could not be stored")
            }
            try png.write(to: URL(fileURLWithPath: file))
        } catch {
            fail(error.localizedDescription)
        }
        exit(0)
    }
}
