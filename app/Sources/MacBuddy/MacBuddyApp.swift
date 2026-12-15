import AppKit
import SwiftUI

@main
struct MacBuddyApp: App {
    @StateObject private var engine: Engine = {
        let e = Engine()
        e.start()
        return e
    }()
    @StateObject private var settings = AppSettings()

    init() {
        // Command line: MacBuddy --install-firmware | --erase-firmware [port]  (quit the app first)
        let args = CommandLine.arguments
        guard let i = args.firstIndex(where: { $0 == "--install-firmware" || $0 == "--erase-firmware" }) else { return }
        let path = args.count > i + 1 ? args[i + 1] : SerialPort.findBoard()
        guard let path else {
            print("No board on USB")
            exit(1)
        }
        do {
            let port = try SerialPort(path: path)
            let f = Flasher(port: port) { frac, text in print(String(format: "%3.0f%%  %@", frac * 100, text)) }
            if args[i] == "--install-firmware" {
                guard let url = Flasher.bundledImage else { throw Flasher.Failure.noImage }
                try f.install(try Data(contentsOf: url))
            } else {
                try f.erase()
            }
            port.close()
            exit(0)
        } catch {
            print("Failed: \(error.localizedDescription)")
            exit(1)
        }
    }

    var body: some Scene {
        MenuBarExtra {
            MenuContent(engine: engine, settings: settings)
        } label: {
            MenuBarLabel(engine: engine, meter: engine.meter, settings: settings)
        }

        Window("Mac Buddy Settings", id: "settings") {
            SettingsView(settings: settings, engine: engine)
        }
        .windowResizability(.contentSize)
    }

}

/// The icon picked in Settings (with the live CPU % if chosen); a warning icon while no board is connected.
struct MenuBarLabel: View {
    @ObservedObject var engine: Engine
    @ObservedObject var meter: CPUMeter
    @ObservedObject var settings: AppSettings

    var body: some View {
        let icon = MenuIcon.named(settings.menuIcon)
        if engine.needsAttention {
            Image(systemName: "display.trianglebadge.exclamationmark")
        } else if icon.showsCPU {
            HStack(spacing: 3) {
                Image(systemName: icon.symbol)
                Text("\(meter.cpu)%").monospacedDigit()
            }
        } else {
            Image(systemName: icon.symbol)
        }
    }
}

struct MenuContent: View {
    @ObservedObject var engine: Engine
    @ObservedObject var settings: AppSettings
    @Environment(\.openWindow) private var openWindow

    var body: some View {
        Text(statusText)
        if let m = engine.lastMessage { Text(m) }
        if engine.stockAlerts > 0 {
            Button(engine.stockAlerts == 1 ? "Dismiss Stock Alert" : "Dismiss \(engine.stockAlerts) Stock Alerts") {
                engine.alerts.dismissAll()
            }
        }
        Divider()
        Menu("Show on Board") {
            let codes = BoardConfig.current.pages
            ForEach(codes, id: \.self) { code in
                if let p = PageKind.all.first(where: { $0.code == code }) {
                    Button(p.title) { engine.show(page: code) }
                }
            }
        }
        .disabled(!isConnected)
        Button("Settings…") {
            openWindow(id: "settings")
            NSApp.activate(ignoringOtherApps: true)
        }
        .keyboardShortcut(",")
        Button("Take Screenshots") { engine.requestScreenshots() }
            .disabled(!isConnected)
        Button("Open Screenshots Folder") {
            try? FileManager.default.createDirectory(at: Screenshots.folder, withIntermediateDirectories: true)
            NSWorkspace.shared.open(Screenshots.folder)
        }
        Divider()
        Button("Quit Mac Buddy") { NSApp.terminate(nil) }
            .keyboardShortcut("q")
    }

    private var isConnected: Bool {
        if case .connected = engine.state { return true }
        return false
    }

    private var statusText: String {
        switch engine.state {
        case .waiting:
            switch settings.connection {
            case .usb: return "Waiting for the board on USB…"
            case .auto: return "Waiting for the board on USB or Bluetooth…"
            case .bluetooth: return "Waiting for the board on Bluetooth…"
            }
        case .noFirmware: return "Board found, but it needs the Mac Buddy firmware (see Settings)"
        case .connected(let p): return "Connected: " + p
        case .busy(let s): return s
        }
    }
}
