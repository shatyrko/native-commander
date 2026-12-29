import Dispatch

struct Stopwatch: Sendable {
    private let start = DispatchTime.now().uptimeNanoseconds

    var milliseconds: Double {
        Double(DispatchTime.now().uptimeNanoseconds - start) / 1_000_000
    }
}
