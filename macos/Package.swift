// swift-tools-version:5.10
import PackageDescription

let package = Package(
    name: "Owlshot",
    platforms: [.macOS(.v14)],
    products: [
        .executable(name: "Owlshot", targets: ["Owlshot"]),
    ],
    targets: [
        .executableTarget(
            name: "Owlshot",
            path: "Sources/Owlshot",
            swiftSettings: [
                .unsafeFlags(["-warnings-as-errors"]),
            ],
            linkerSettings: [
                .linkedFramework("AppKit"),
                .linkedFramework("ScreenCaptureKit"),
                .linkedFramework("Vision"),
                .linkedFramework("AVFoundation"),
                .linkedFramework("AVKit"),
                .linkedFramework("Carbon"),
                .linkedFramework("ServiceManagement"),
            ]
        ),
    ]
)
