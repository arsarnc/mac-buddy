// swift-tools-version:5.10
// Mac Buddy menu bar app. Build the .app with ./build.sh (no Xcode needed).
import PackageDescription

let package = Package(
    name: "MacBuddy",
    platforms: [.macOS(.v14)],
    targets: [
        .executableTarget(
            name: "MacBuddy",
            path: "Sources/MacBuddy",
            linkerSettings: [
                .linkedFramework("IOKit"),
                .linkedFramework("SystemConfiguration"),
                .linkedFramework("ServiceManagement"),
                .linkedFramework("EventKit"),
                .linkedFramework("CoreLocation"),
                .linkedFramework("CoreBluetooth"),
            ]
        )
    ]
)
