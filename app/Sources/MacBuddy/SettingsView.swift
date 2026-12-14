import AppKit
import SwiftUI

struct SettingsView: View {
    @ObservedObject var settings: AppSettings
    @ObservedObject var engine: Engine

    private let dimChoices: [(String, Int)] = [
        ("Only when the Mac stops sending", 0), ("After 1 minute without a touch", 60),
        ("After 5 minutes without a touch", 300), ("After 15 minutes without a touch", 900),
        ("After 30 minutes without a touch", 1800),
    ]

    var body: some View {
        TabView {
            Form {
                BoardSection(engine: engine)

                Section("Display") {
                    LabeledContent("Brightness") {
                        HStack {
                            Slider(value: Binding(get: { Double(settings.brightness) },
                                                  set: { settings.brightness = Int($0) }),
                                   in: 10...100, step: 5)
                            Text("\(settings.brightness)%").monospacedDigit().frame(width: 40, alignment: .trailing)
                        }
                    }
                    Picker("Dim the screen", selection: $settings.idleDim) {
                        ForEach(dimChoices, id: \.1) { Text($0.0).tag($0.1) }
                    }
                    Picker("Go back to the Clock page", selection: $settings.homeAfter) {
                        Text("Never").tag(0)
                        Text("After 1 minute without a touch").tag(60)
                        Text("After 5 minutes without a touch").tag(300)
                        Text("After 15 minutes without a touch").tag(900)
                    }
                    .disabled(settings.pagesOff.contains("clock"))
                }

                Section {
                    Picker("Menu bar icon", selection: $settings.menuIcon) {
                        ForEach(MenuIcon.all) { icon in
                            Label(icon.title, systemImage: icon.symbol).tag(icon.id)
                        }
                    }
                    Toggle("Open Mac Buddy at login", isOn: $settings.openAtLogin)
                    if let e = settings.loginError {
                        Text(e).font(.caption).foregroundStyle(.red)
                    }
                    Toggle("Hide Mac name, IP address and project names", isOn: $settings.anonymize)
                } header: {
                    Text("General")
                } footer: {
                    Text("Hiding names is useful before sharing screenshots of the board.")
                        .font(.caption).foregroundStyle(.secondary)
                }
            }
            .formStyle(.grouped)
            .tabItem { Label("General", systemImage: "gearshape") }

            Form {
                Section {
                    ForEach(Array(settings.orderedPages.enumerated()), id: \.element.id) { i, page in
                        HStack(spacing: 10) {
                            Image(systemName: page.symbol)
                                .frame(width: 20)
                                .foregroundStyle(.secondary)
                            VStack(alignment: .leading, spacing: 2) {
                                Text(page.title)
                                Text(page.detail).font(.caption).foregroundStyle(.secondary)
                            }
                            Spacer()
                            Button { settings.move(page.id, by: -1) } label: { Image(systemName: "chevron.up") }
                                .buttonStyle(.borderless)
                                .disabled(i == 0)
                            Button { settings.move(page.id, by: 1) } label: { Image(systemName: "chevron.down") }
                                .buttonStyle(.borderless)
                                .disabled(i == settings.orderedPages.count - 1)
                            Toggle("", isOn: Binding(
                                get: { !settings.pagesOff.contains(page.id) },
                                set: { on in
                                    if on { settings.pagesOff.remove(page.id) } else { settings.pagesOff.insert(page.id) }
                                }))
                                .labelsHidden()
                                .toggleStyle(.switch)
                                .controlSize(.small)
                        }
                    }
                } header: {
                    Text("Pages")
                } footer: {
                    Text("Swipe left or right on the board to move between pages, in this order.")
                        .font(.caption).foregroundStyle(.secondary)
                }
            }
            .formStyle(.grouped)
            .tabItem { Label("Pages", systemImage: "rectangle.stack") }

            Form {
                WeatherSection(settings: settings)
            }
            .formStyle(.grouped)
            .tabItem { Label("Weather", systemImage: "cloud.sun") }

            Form {
                StocksSection(settings: settings)
            }
            .formStyle(.grouped)
            .tabItem { Label("Stocks", systemImage: "chart.line.uptrend.xyaxis") }
        }
        .padding(.top, 8)
        .frame(width: 500)
        .frame(minHeight: 460, idealHeight: 540, maxHeight: 1400)
    }

}

/// Connection status and firmware: install / update / erase.
struct BoardSection: View {
    @ObservedObject var engine: Engine

    var body: some View {
        Section {
            LabeledContent("Status") {
                HStack(spacing: 6) {
                    Circle().fill(statusColor).frame(width: 8, height: 8)
                    Text(statusText).foregroundStyle(.secondary).multilineTextAlignment(.trailing)
                }
            }
            if let p = engine.flashProgress {
                ProgressView(value: p)
            } else {
                if case .noFirmware = engine.state {
                    HStack {
                        Text("This board doesn't have the Mac Buddy firmware yet.")
                        Spacer()
                        Button("Install Firmware") { confirmInstall() }
                            .buttonStyle(.borderedProminent)
                            .disabled(bundled == nil)
                    }
                }
                if let v = engine.boardVersion {
                    LabeledContent("Firmware") {
                        HStack {
                            Text(v)
                            if let b = bundled, isNewer(b, than: v) {
                                Button("Update to \(b)") { engine.request(.install) }
                            }
                        }
                    }
                }
                if let m = engine.lastMessage, m.contains("irmware") {
                    Text(m).font(.caption).foregroundStyle(.secondary)
                }
            }
        } header: {
            Text("Board")
        }

        Section {
            HStack {
                Button("Reinstall Firmware") { confirmInstall() }
                Button("Erase Firmware…") { confirmErase() }
                Spacer()
            }
            .disabled(!hasBoard || engine.flashProgress != nil)
        } header: {
            Text("Firmware")
        } footer: {
            Text("This app includes firmware \(bundled ?? "(none: build with app/build.sh)"). Installing takes "
                 + "about a minute: keep the cable plugged in. Erasing wipes the board's whole flash; it stays "
                 + "blank until you install again.")
                .font(.caption).foregroundStyle(.secondary)
        }
    }

    private var bundled: String? { Flasher.bundledImage != nil ? Flasher.bundledVersion : nil }

    private var hasBoard: Bool {
        switch engine.state {
        case .connected, .noFirmware: return true
        default: return false
        }
    }

    private func isNewer(_ a: String, than b: String) -> Bool {
        let x = a.split(separator: ".").map { Int($0) ?? 0 }, y = b.split(separator: ".").map { Int($0) ?? 0 }
        for i in 0..<max(x.count, y.count) where (i < x.count ? x[i] : 0) != (i < y.count ? y[i] : 0) {
            return (i < x.count ? x[i] : 0) > (i < y.count ? y[i] : 0)
        }
        return false
    }

    private func confirmInstall() {
        let a = NSAlert()
        a.messageText = "Install Mac Buddy firmware \(bundled ?? "")?"
        a.informativeText = "This replaces whatever is on the board now. Keep the USB cable plugged in until it finishes (about a minute)."
        a.addButton(withTitle: "Install")
        a.addButton(withTitle: "Cancel")
        if a.runModal() == .alertFirstButtonReturn { engine.request(.install) }
    }

    private func confirmErase() {
        let a = NSAlert()
        a.alertStyle = .warning
        a.messageText = "Erase the board's firmware?"
        a.informativeText = "This wipes the board's whole flash memory, including any factory demo. The screen stays dark until you install firmware again. This can't be undone."
        a.addButton(withTitle: "Erase")
        a.addButton(withTitle: "Cancel")
        a.buttons.first?.hasDestructiveAction = true
        if a.runModal() == .alertFirstButtonReturn { engine.request(.erase) }
    }

    private var statusText: String {
        switch engine.state {
        case .waiting: return "Not connected. Plug the board in with a USB-C data cable."
        case .noFirmware(let p): return "Board found on \((p as NSString).lastPathComponent), no Mac Buddy firmware"
        case .connected(let p): return "Connected on \((p as NSString).lastPathComponent)"
        case .busy(let s): return s
        }
    }

    private var statusColor: Color {
        switch engine.state {
        case .waiting: return .red
        case .noFirmware, .busy: return .orange
        default: return .green
        }
    }
}

/// City list (first = shown first on the board), search to add, °C / °F.
/// Location status for Settings (LocationService calls back on the main thread).
final class LocationStatus: ObservableObject {
    @Published var text = ""
    init() {
        LocationService.shared.onChange = { [weak self] in self?.refresh() }
        refresh()
    }
    func refresh() {
        let s = LocationService.shared
        switch s.status {
        case .off: text = ""
        case .asking: text = "Waiting for you to allow Location access…"
        case .denied: text = "Location access is off: System Settings > Privacy & Security > Location Services"
        case .locating: text = "Finding your location…"
        case .ok: text = s.city.map { "Now: " + $0.name + ($0.detail.isEmpty ? "" : " (" + $0.detail + ")") } ?? ""
        }
    }
}

struct WeatherSection: View {
    @ObservedObject var settings: AppSettings
    @StateObject private var model = CitySearch()
    @StateObject private var location = LocationStatus()

    var body: some View {
        Section {
            Toggle(isOn: $settings.useLocation) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("Use my current location")
                    Text(location.text.isEmpty ? "Shown first on the board, and follows you when you move" : location.text)
                        .font(.caption).foregroundStyle(.secondary)
                }
            }
            .onChange(of: settings.useLocation) { _, on in
                LocationService.shared.setEnabled(on && !settings.pagesOff.contains("weather"))
            }
            ForEach(Array(settings.cities.enumerated()), id: \.element.id) { i, city in
                HStack(spacing: 10) {
                    Image(systemName: i == 0 && !settings.useLocation ? "star.fill" : "mappin")
                        .frame(width: 20)
                        .foregroundStyle(i == 0 && !settings.useLocation ? Color.yellow : Color.secondary)
                    VStack(alignment: .leading, spacing: 2) {
                        Text(city.name)
                        Text(city.detail).font(.caption).foregroundStyle(.secondary)
                    }
                    Spacer()
                    Button { settings.moveCity(city.id, by: -1) } label: { Image(systemName: "chevron.up") }
                        .buttonStyle(.borderless)
                        .disabled(i == 0)
                    Button { settings.moveCity(city.id, by: 1) } label: { Image(systemName: "chevron.down") }
                        .buttonStyle(.borderless)
                        .disabled(i == settings.cities.count - 1)
                    Button { settings.cities.removeAll { $0.id == city.id } } label: {
                        Image(systemName: "minus.circle.fill").foregroundStyle(.red)
                    }
                    .buttonStyle(.borderless)
                }
            }
            if settings.cities.count < WeatherService.maxCities - (settings.useLocation ? 1 : 0) {
                HStack {
                    TextField("Add a city", text: $model.query, prompt: Text("Search for a city, e.g. Chiang Mai"))
                        .onSubmit(model.run)
                    if model.searching { ProgressView().controlSize(.small) }
                    Button("Search", action: model.run).disabled(model.query.trimmingCharacters(in: .whitespaces).isEmpty)
                }
                if let e = model.error {
                    Text(e).font(.caption).foregroundStyle(.secondary)
                }
                ForEach(model.results) { city in
                    Button {
                        if !settings.cities.contains(where: { $0.id == city.id }) { settings.cities.append(city) }
                        model.results = []
                        model.query = ""
                    } label: {
                        HStack {
                            Image(systemName: "plus.circle").foregroundStyle(Color.accentColor)
                            Text(city.name)
                            Text(city.detail).foregroundStyle(.secondary)
                            Spacer()
                        }
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                }
            }
            Picker("Units", selection: $settings.fahrenheit) {
                Text("°C, km/h").tag(false)
                Text("°F, mph").tag(true)
            }
            .pickerStyle(.segmented)
        } header: {
            Text("Weather")
        } footer: {
            Text(settings.cities.isEmpty
                 ? "Add a city to show the Weather page. Forecasts come from Open-Meteo (free, no account)."
                 : "Up to \(WeatherService.maxCities) cities. The board lists them as cards (drag to scroll); tap one for the full forecast. Updates every 15 minutes from Open-Meteo.")
                .font(.caption).foregroundStyle(.secondary)
        }
    }
}

/// State for the city search box (no @State: the Command Line Tools have no SwiftUI macro plugin).
final class CitySearch: ObservableObject {
    @Published var query = ""
    @Published var results: [City] = []
    @Published var searching = false
    @Published var error: String?

    func run() {
        let q = query.trimmingCharacters(in: .whitespaces)
        guard !q.isEmpty else { return }
        searching = true
        error = nil
        Task { @MainActor in
            defer { searching = false }
            do {
                results = try await City.search(q)
                if results.isEmpty { error = "No places found for \"\(q)\"." }
            } catch {
                results = []
                self.error = "Search failed: \(error.localizedDescription)"
            }
        }
    }
}

/// Ticker list (board order), Yahoo search to add.
struct StocksSection: View {
    @ObservedObject var settings: AppSettings
    @StateObject private var model = TickerSearch()

    var body: some View {
        Section {
            ForEach(Array(settings.tickers.enumerated()), id: \.element.id) { i, t in
                HStack(spacing: 10) {
                    Text(t.symbol).font(.body.monospaced()).frame(minWidth: 80, alignment: .leading)
                    VStack(alignment: .leading, spacing: 2) {
                        Text(t.name).lineLimit(1)
                        Text(t.exchange).font(.caption).foregroundStyle(.secondary)
                    }
                    Spacer()
                    Button { settings.moveTicker(t.id, by: -1) } label: { Image(systemName: "chevron.up") }
                        .buttonStyle(.borderless)
                        .disabled(i == 0)
                    Button { settings.moveTicker(t.id, by: 1) } label: { Image(systemName: "chevron.down") }
                        .buttonStyle(.borderless)
                        .disabled(i == settings.tickers.count - 1)
                    Button { settings.tickers.removeAll { $0.id == t.id } } label: {
                        Image(systemName: "minus.circle.fill").foregroundStyle(.red)
                    }
                    .buttonStyle(.borderless)
                }
            }
            if settings.tickers.count < StockService.maxTickers {
                HStack {
                    TextField("Add a symbol", text: $model.query, prompt: Text("Company or symbol, e.g. Apple, PTT.BK, BTC-USD"))
                        .onSubmit(model.run)
                    if model.searching { ProgressView().controlSize(.small) }
                    Button("Search", action: model.run)
                        .disabled(model.query.trimmingCharacters(in: .whitespaces).isEmpty)
                }
                if let e = model.error {
                    Text(e).font(.caption).foregroundStyle(.secondary)
                }
                ForEach(model.results) { t in
                    Button {
                        if !settings.tickers.contains(where: { $0.id == t.id }) { settings.tickers.append(t) }
                        model.results = []
                        model.query = ""
                    } label: {
                        HStack {
                            Image(systemName: "plus.circle").foregroundStyle(Color.accentColor)
                            Text(t.symbol).font(.body.monospaced())
                            Text(t.name).lineLimit(1)
                            Spacer()
                            Text(t.exchange).font(.caption).foregroundStyle(.secondary)
                        }
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                }
            }
        } header: {
            Text("Stocks")
        } footer: {
            Text(settings.tickers.isEmpty
                 ? "Add a symbol to show the Stocks page: stocks, ETFs, indexes, crypto or currencies."
                 : "Up to \(StockService.maxTickers) symbols. Tap one on the board for its chart. Prices come from Yahoo Finance (unofficial, no account) every minute and may be delayed.")
                .font(.caption).foregroundStyle(.secondary)
        }
    }
}

final class TickerSearch: ObservableObject {
    @Published var query = ""
    @Published var results: [Ticker] = []
    @Published var searching = false
    @Published var error: String?

    func run() {
        let q = query.trimmingCharacters(in: .whitespaces)
        guard !q.isEmpty else { return }
        searching = true
        error = nil
        Task { @MainActor in
            defer { searching = false }
            do {
                results = try await StockService.search(q)
                if results.isEmpty { error = "Nothing found for \"\(q)\"." }
            } catch {
                results = []
                self.error = "Search failed: \(error.localizedDescription)"
            }
        }
    }
}
