import AppKit

/// A disk, a stick, a network folder or a disk image that can be opened.
struct Volume: Equatable, Sendable {
    let path: String
    let name: String
    let isEjectable: Bool
    let isLocal: Bool
    let free: UInt64?

    var symbol: String {
        if !isLocal { return "externaldrive.connected.to.line.below" }
        return path == "/" ? "internaldrive" : "externaldrive"
    }
}

enum Volumes {
    private static let keys: Set<URLResourceKey> = [
        .volumeLocalizedNameKey, .volumeIsEjectableKey, .volumeIsRemovableKey, .volumeIsLocalKey,
        .volumeIsInternalKey, .volumeAvailableCapacityForImportantUsageKey,
    ]

    /// A network folder that does not answer lets this wait, so it is asked for in the background.
    static func all() async -> [Volume] {
        await withCheckedContinuation { continuation in
            DispatchQueue.global(qos: .userInitiated).async {
                continuation.resume(returning: read())
            }
        }
    }

    private static func read() -> [Volume] {
        let urls = FileManager.default.mountedVolumeURLs(
            includingResourceValuesForKeys: Array(keys), options: [.skipHiddenVolumes])
        return (urls ?? []).map { url in
            let values = try? url.resourceValues(forKeys: keys)
            let isLocal = values?.volumeIsLocal ?? true
            let free = values?.volumeAvailableCapacityForImportantUsage
            let path = Paths.of(url)
            return Volume(
                path: path, name: values?.volumeLocalizedName ?? nameOf(path),
                isEjectable: path != "/"
                    && (values?.volumeIsEjectable == true || values?.volumeIsRemovable == true
                        || values?.volumeIsInternal == false || !isLocal),
                isLocal: isLocal, free: free.flatMap { $0 > 0 ? UInt64($0) : nil })
        }
    }

    /// The name of the disk that macOS started from.
    static let startupName: String = {
        let values = try? URL(fileURLWithPath: "/").resourceValues(forKeys: [.volumeLocalizedNameKey])
        return values?.volumeLocalizedName ?? "Macintosh HD"
    }()

    static func eject(_ path: String, failed: @escaping @MainActor (String) -> Void) {
        FileManager.default.unmountVolume(
            at: URL(fileURLWithPath: path), options: [.allPartitionsAndEjectDisk, .withoutUI]
        ) { error in
            guard let message = error?.localizedDescription else { return }
            Task { @MainActor in failed(message) }
        }
    }
}
