// swift-tools-version: 6.0
import PackageDescription

// build.sh builds the core and puts it here before it builds this package.
let coreFolder = "\(Context.packageDirectory)/build/core"

let package = Package(
    name: "NativeCommander",
    platforms: [.macOS(.v14)],
    targets: [
        .systemLibrary(name: "CNativeCommander"),
        .executableTarget(
            name: "NativeCommander",
            dependencies: ["CNativeCommander"],
            linkerSettings: [
                .unsafeFlags(["-L\(coreFolder)"]),
                .linkedLibrary("native_commander"),
            ]
        ),
        .testTarget(name: "NativeCommanderTests", dependencies: ["NativeCommander"]),
    ]
)
