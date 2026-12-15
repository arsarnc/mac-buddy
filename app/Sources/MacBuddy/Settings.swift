import Foundation
import ServiceManagement

/// A page the board can show on its main (swipe) screen.
struct PageKind: Identifiable, Hashable {
    let id: String
    let code: Int  // sent to the board
    let title: String
    let detail: String
    let symbol: String

    static let all: [PageKind] = [
        PageKind(id: "sys", code: 0, title: "Mac stats", detail: "CPU, GPU, memory, network, temperature, battery, disk",
                 symbol: "cpu"),
        PageKind(id: "claude", code: 1, title: "Claude Code", detail: "Token usage from Claude Code on this Mac",
                 symbol: "sparkles"),
        PageKind(id: "weather", code: 2, title: "Weather", detail: "Forecast for the cities you pick below",
                 symbol: "cloud.sun"),
        PageKind(id: "music", code: 4, title: "Now Playing",
                 detail: "Apple Music or Spotify: song, artwork and play / pause / skip buttons",
                 symbol: "music.note"),
        PageKind(id: "calendar", code: 5, title: "Calendar",
                 detail: "Your next meeting with a countdown, and the rest of today and tomorrow",
                 symbol: "calendar"),
        PageKind(id: "clock", code: 6, title: "Clock",
                 detail: "Big clock, world clocks for your Weather cities, and a summary of the other pages",
                 symbol: "clock"),
        PageKind(id: "stocks", code: 3, title: "Stocks", detail: "Prices for the symbols you pick below",
                 symbol: "chart.line.uptrend.xyaxis"),
    ]
}

/// How the app reaches the board (Settings > Connection).
enum Connection: String, CaseIterable, Identifiable {
    case usb, auto, bluetooth
    var id: String { rawValue }
    var title: String {
        switch self {
        case .usb: return "USB only"
        case .auto: return "USB, or Bluetooth when unplugged"
        case .bluetooth: return "Bluetooth only"
        }
    }
}

/// Choices for the menu bar icon (General tab).
struct MenuIcon: Identifiable {
    let id: String
    let title: String
    let symbol: String
    var showsCPU = false

    static let all: [MenuIcon] = [
        MenuIcon(id: "display", title: "Display", symbol: "display"),
        MenuIcon(id: "gauge", title: "Gauge", symbol: "gauge.with.dots.needle.33percent"),
        MenuIcon(id: "side", title: "Side screen", symbol: "rectangle.portrait.on.rectangle.portrait"),
        MenuIcon(id: "cpu", title: "CPU", symbol: "cpu"),
        MenuIcon(id: "chart", title: "Bar chart", symbol: "chart.bar.xaxis"),
        MenuIcon(id: "live", title: "Display + live CPU %", symbol: "display", showsCPU: true),
    ]

    static func named(_ id: String) -> MenuIcon { all.first { $0.id == id } ?? all[0] }
}

/// User settings, stored in UserDefaults. The sender thread reads them through `BoardConfig.current`.
final class AppSettings: ObservableObject {
    private let d = UserDefaults.standard

    @Published var pageOrder: [String] { didSet { d.set(pageOrder, forKey: "pageOrder") } }
    @Published var pagesOff: Set<String> { didSet { d.set(Array(pagesOff), forKey: "pagesOff") } }
    @Published var brightness: Int { didSet { d.set(brightness, forKey: "brightness") } }
    @Published var idleDim: Int { didSet { d.set(idleDim, forKey: "idleDim") } }  // seconds, 0 = never
    @Published var homeAfter: Int { didSet { d.set(homeAfter, forKey: "homeAfter") } }  // back to Clock; 0 = never
    @Published var anonymize: Bool { didSet { d.set(anonymize, forKey: "anonymize") } }
    @Published var menuIcon: String { didSet { d.set(menuIcon, forKey: "menuIcon") } }
    @Published var cities: [City] { didSet { d.set(try? JSONEncoder().encode(cities), forKey: "cities") } }
    @Published var fahrenheit: Bool { didSet { d.set(fahrenheit, forKey: "fahrenheit") } }
    @Published var useLocation: Bool { didSet { d.set(useLocation, forKey: "useLocation") } }
    @Published var connection: Connection { didSet { d.set(connection.rawValue, forKey: "connection") } }
    var useBluetooth: Bool { connection != .usb }
    @Published var tickers: [Ticker] { didSet { d.set(try? JSONEncoder().encode(tickers), forKey: "tickers") } }
    @Published var openAtLogin: Bool {
        didSet {
            guard openAtLogin != (SMAppService.mainApp.status == .enabled) else { return }
            do {
                if openAtLogin { try SMAppService.mainApp.register() } else { try SMAppService.mainApp.unregister() }
            } catch {
                loginError = error.localizedDescription
            }
        }
    }
    @Published var loginError: String?

    init() {
        let known = PageKind.all.map(\.id)
        let saved = (d.stringArray(forKey: "pageOrder") ?? []).filter(known.contains)
        pageOrder = saved + known.filter { !saved.contains($0) }  // new pages go to the end
        pagesOff = Set(d.stringArray(forKey: "pagesOff") ?? [])
        brightness = d.object(forKey: "brightness") as? Int ?? 80
        idleDim = d.integer(forKey: "idleDim")
        homeAfter = d.integer(forKey: "homeAfter")
        anonymize = d.bool(forKey: "anonymize")
        menuIcon = d.string(forKey: "menuIcon") ?? "display"
        cities = BoardConfig.savedCities(d)
        fahrenheit = d.bool(forKey: "fahrenheit")
        useLocation = d.bool(forKey: "useLocation")
        connection = BoardConfig.savedConnection(d)
        tickers = BoardConfig.saved(d, "tickers")
        openAtLogin = SMAppService.mainApp.status == .enabled
    }

    var orderedPages: [PageKind] { pageOrder.compactMap { id in PageKind.all.first { $0.id == id } } }

    func move(_ id: String, by step: Int) {
        guard let i = pageOrder.firstIndex(of: id), pageOrder.indices.contains(i + step) else { return }
        pageOrder.swapAt(i, i + step)
    }

    func moveCity(_ id: String, by step: Int) {
        guard let i = cities.firstIndex(where: { $0.id == id }), cities.indices.contains(i + step) else { return }
        cities.swapAt(i, i + step)
    }

    func moveTicker(_ id: String, by step: Int) {
        guard let i = tickers.firstIndex(where: { $0.id == id }), tickers.indices.contains(i + step) else { return }
        tickers.swapAt(i, i + step)
    }
}

/// What the board needs to know about the settings, read on the sender thread.
struct BoardConfig {
    var pages: [Int]
    var brightness: Int
    var idleDim: Int
    var homeAfter: Int
    var anonymize: Bool
    var cities: [City]
    var fahrenheit: Bool
    var useLocation: Bool
    var connection: Connection
    var tickers: [Ticker]

    var useBluetooth: Bool { connection != .usb }
    var useUSB: Bool { connection != .bluetooth }

    static func savedConnection(_ d: UserDefaults) -> Connection {
        Connection(rawValue: d.string(forKey: "connection") ?? "") ?? (d.bool(forKey: "useBluetooth") ? .auto : .usb)
    }

    static func savedCities(_ d: UserDefaults) -> [City] { saved(d, "cities") }

    static func saved<T: Decodable>(_ d: UserDefaults, _ key: String) -> [T] {
        guard let data = d.data(forKey: key) else { return [] }
        return (try? JSONDecoder().decode([T].self, from: data)) ?? []
    }

    static var current: BoardConfig {
        let d = UserDefaults.standard
        let off = Set(d.stringArray(forKey: "pagesOff") ?? [])
        let order = d.stringArray(forKey: "pageOrder") ?? PageKind.all.map(\.id)
        var pages = order.compactMap { id in PageKind.all.first { $0.id == id && !off.contains(id) }?.code }
        for p in PageKind.all where !order.contains(p.id) && !off.contains(p.id) { pages.append(p.code) }
        let cities = savedCities(d)
        let tickers: [Ticker] = saved(d, "tickers")
        let useLocation = d.bool(forKey: "useLocation")
        if cities.isEmpty && !useLocation { pages.removeAll { $0 == 2 } }  // nothing to show yet
        if tickers.isEmpty { pages.removeAll { $0 == 3 } }
        return BoardConfig(pages: pages, brightness: d.object(forKey: "brightness") as? Int ?? 80,
                           idleDim: d.integer(forKey: "idleDim"), homeAfter: d.integer(forKey: "homeAfter"),
                           anonymize: d.bool(forKey: "anonymize"),
                           cities: cities, fahrenheit: d.bool(forKey: "fahrenheit"), useLocation: useLocation,
                           connection: savedConnection(d), tickers: tickers)
    }

    var json: [String: Any] {
        ["pg": pages, "br": brightness, "idle": idleDim, "home": pages.contains(6) ? homeAfter : 0]
    }
}
