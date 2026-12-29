import AppKit
import QuartzCore

/// Measures a real window with a real folder and prints the result. The Linux version does the same
/// steps and prints the same report.
@MainActor
final class Benchmark: NSObject {
    private static let rounds = 5
    private static let patience = Duration.seconds(60)
    /// For a main thread that is blocked and cannot even give up.
    private static let lastResort = DispatchTimeInterval.seconds(90)

    private let controller: MainWindowController
    private let arguments: Arguments
    private let sinceStart: Stopwatch
    private var report = Report()

    private var displayLink: CADisplayLink?
    /// Points per second.
    private var speed = 0.0
    private var scrollTime = Stopwatch()
    private var sinceFrame = Stopwatch()

    private var table: FileTable { controller.table }

    /// `sinceStart` runs since the start of the program.
    init(controller: MainWindowController, arguments: Arguments, sinceStart: Stopwatch) {
        self.controller = controller
        self.arguments = arguments
        self.sinceStart = sinceStart
    }

    /// Ends the program with 0, or with 1 if the folder or the window did not appear.
    func start() {
        // macOS stops drawing a window that others cover, and this one is started from a terminal.
        controller.window?.level = .floating
        controller.window?.orderFrontRegardless()

        controller.onOpened = { [weak self] error in self?.opened(error) }
        controller.start(folders: [arguments.folders.first ?? NSHomeDirectory(), "/"])
        Task {
            // On a screen that sleeps, the frames would be waited for forever.
            try? await Task.sleep(for: Self.patience)
            printReport()
            fail("the screen asked for no frames; is it on, and is the window visible?")
        }
        DispatchQueue.global().asyncAfter(deadline: .now() + Self.lastResort) {
            let message = "NativeCommander: the window is blocked, probably by a service of macOS\n"
            FileHandle.standardError.write(Data(message.utf8))
            // Without the usual cleaning up, which could wait for the blocked thread.
            _exit(1)
        }
    }

    private func opened(_ error: String?) {
        if let error {
            fail(error)
        }
        draw()
        report.filled = sinceStart.milliseconds
        report.read = controller.readMilliseconds
        report.entries = table.listing?.total ?? 0
        report.visibleRows = table.tableView.rows(in: table.tableView.visibleRect).length
        let screen = controller.window?.screen ?? NSScreen.main
        report.refreshRate = Double(max(screen?.maximumFramesPerSecond ?? 60, 1))
        let system = ProcessInfo.processInfo.operatingSystemVersion
        report.toolkit =
            "AppKit, macOS \(system.majorVersion).\(system.minorVersion), \(Int(report.refreshRate)) Hz"

        measureSorting()
        measureFiltering()
        startScroll("slow, like a wheel", speed: 2_000)
    }

    /// Lays out, draws and hands the result to the window server now, not at the end of the event.
    private func draw() {
        controller.window?.layoutIfNeeded()
        controller.window?.displayIfNeeded()
        CATransaction.flush()
    }

    /// From the click on a header until the rows are drawn again.
    private func measureSorting() {
        for column in Column.allCases {
            var up = Report.Line(name: "sort by \(column.rawValue), up")
            var down = Report.Line(name: "sort by \(column.rawValue), down")
            for _ in 0..<Self.rounds {
                down.milliseconds.append(time { table.sort(by: column, ascending: false) })
                up.milliseconds.append(time { table.sort(by: column, ascending: true) })
            }
            report.lines += [up, down]
        }
        table.sort(by: .name, ascending: true)
    }

    /// From a change of the text until the rows are drawn again.
    private func measureFiltering() {
        for (name, text) in [("a letter", "e"), ("a word", "report"), ("no match", "zzzz")] {
            var line = Report.Line(name: "filter, \(name)")
            for _ in 0..<Self.rounds {
                controller.filterText = ""
                draw()
                line.milliseconds.append(time { controller.filterText = text })
            }
            report.lines.append(line)
        }
        controller.filterText = ""
        draw()
    }

    private func time(_ change: () -> Void) -> Double {
        let stopwatch = Stopwatch()
        change()
        draw()
        return stopwatch.milliseconds
    }

    // MARK: Scrolling

    private var scrollRange: Double {
        let visible = table.scrollView.contentView.bounds.height
        return max(1, table.tableView.frame.height - visible)
    }

    private func startScroll(_ name: String, speed: Double) {
        self.speed = speed
        report.scrolls.append(Report.Scroll(name: name))
        scroll(to: 0)
        draw()
        scrollTime = Stopwatch()
        sinceFrame = Stopwatch()

        let link = table.tableView.displayLink(target: self, selector: #selector(onFrame(_:)))
        let rate = Float(report.refreshRate)
        link.preferredFrameRateRange = CAFrameRateRange(
            minimum: min(60, rate), maximum: rate, preferred: rate)
        link.add(to: .main, forMode: .common)
        displayLink = link
    }

    /// The screen calls this once for every frame it is about to show.
    @objc private func onFrame(_ link: CADisplayLink) {
        let last = report.scrolls.count - 1
        report.scrolls[last].intervals.append(sinceFrame.milliseconds)
        sinceFrame = Stopwatch()

        let seconds = scrollTime.milliseconds / 1000
        guard seconds < arguments.seconds else {
            finishScroll()
            return
        }
        let work = Stopwatch()
        // Down and up again, so that a short list does not end before the time is over.
        let way = (seconds * speed).truncatingRemainder(dividingBy: 2 * scrollRange)
        scroll(to: way <= scrollRange ? way : 2 * scrollRange - way)
        draw()
        report.scrolls[last].work.append(work.milliseconds)
    }

    private func scroll(to y: Double) {
        let clip = table.scrollView.contentView
        clip.scroll(to: NSPoint(x: clip.bounds.origin.x, y: y))
        table.scrollView.reflectScrolledClipView(clip)
    }

    private func finishScroll() {
        displayLink?.invalidate()
        displayLink = nil
        if report.scrolls.count == 1 {
            startScroll("fast, the whole list", speed: scrollRange / arguments.seconds)
        } else {
            printReport()
            exit(0)
        }
    }

    private func printReport() {
        let text = arguments.json ? report.json : report.table
        FileHandle.standardOutput.write(Data(text.utf8))
    }
}

/// Ends the program with a message.
func fail(_ message: String, code: Int32 = 1) -> Never {
    FileHandle.standardError.write(Data("NativeCommander: \(message)\n".utf8))
    exit(code)
}
