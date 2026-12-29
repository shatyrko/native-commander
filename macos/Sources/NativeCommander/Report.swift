import Foundation

/// The results of the window benchmark, printed in the same form as on Linux.
struct Report {
    struct Line {
        let name: String
        var milliseconds: [Double] = []
    }

    struct Scroll {
        let name: String
        var intervals: [Double] = []
        var work: [Double] = []

        /// Frames that came so late that the screen showed the one before them twice.
        func late(refreshRate: Double) -> Int {
            intervals.count { $0 > 1.5 * 1000 / refreshRate }
        }
    }

    var entries = 0
    var visibleRows = 0
    var refreshRate = 60.0
    var toolkit = ""
    var filled = 0.0
    var read = 0.0
    var lines: [Line] = []
    var scrolls: [Scroll] = []

    var table: String {
        var out = "Window: \(entries) entries, \(visibleRows) rows visible (\(toolkit))\n"
        out += name("") + "      median       worst\n"
        out += name("start to filled window") + cell(filled) + "\n"
        out += name("  of that, reading the folder") + cell(read) + "\n"
        for line in lines {
            out +=
                name(line.name) + cell(median(line.milliseconds)) + cell(worst(line.milliseconds))
                + "\n"
        }
        out +=
            name("Scrolling")
            + "      frames  late       every       worst        work       worst\n"
        for scroll in scrolls {
            out += name(scroll.name)
            out += String(
                format: "%12ld%6ld", scroll.intervals.count, scroll.late(refreshRate: refreshRate))
            out += cell(median(scroll.intervals)) + cell(worst(scroll.intervals))
            out += cell(median(scroll.work)) + cell(worst(scroll.work)) + "\n"
        }
        return out
    }

    /// All names are made in this program from plain letters, so nothing has to be escaped.
    var json: String {
        let results = lines.map { line in
            """
                {"name": "\(line.name)", "median_ms": \(number(median(line.milliseconds))), \
            "worst_ms": \(number(worst(line.milliseconds)))}
            """
        }
        let scrolling = scrolls.map { scroll in
            """
                {"name": "\(scroll.name)", "frames": \(scroll.intervals.count), \
            "late": \(scroll.late(refreshRate: refreshRate)), \
            "interval_median_ms": \(number(median(scroll.intervals))), \
            "interval_worst_ms": \(number(worst(scroll.intervals))), \
            "work_median_ms": \(number(median(scroll.work))), \
            "work_worst_ms": \(number(worst(scroll.work)))}
            """
        }
        return """
            {
              "benchmark": "window",
              "system": "macos-\(architecture)",
              "toolkit": "\(toolkit)",
              "entries": \(entries),
              "rows_visible": \(visibleRows),
              "filled_ms": \(number(filled)),
              "read_ms": \(number(read)),
              "results": [
            \(results.joined(separator: ",\n"))
              ],
              "scrolling": [
            \(scrolling.joined(separator: ",\n"))
              ]
            }

            """
    }

    private func name(_ text: String) -> String {
        text.padding(toLength: 30, withPad: " ", startingAt: 0)
    }

    private func cell(_ value: Double) -> String {
        String(format: "%9.2f ms", value)
    }

    private func number(_ value: Double) -> String {
        String(format: "%.3f", value)
    }

    private var architecture: String {
        #if arch(arm64)
            "arm64"
        #else
            "x86_64"
        #endif
    }
}

func median(_ values: [Double]) -> Double {
    values.isEmpty ? 0 : values.sorted()[values.count / 2]
}

func worst(_ values: [Double]) -> Double {
    values.max() ?? 0
}
