import Foundation

/// A ticker picked in Settings: stocks, ETFs, indexes, crypto, currencies (Yahoo Finance symbols).
struct Ticker: Codable, Hashable, Identifiable {
    var symbol: String  // "AAPL", "PTT.BK", "BTC-USD", "^SET.BK"
    var name: String
    var exchange: String
    var lines: [Double]? = nil  // price lines: the board flashes when the price crosses one

    var id: String { symbol }
    static let maxLines = 4
}

/// Prices from Yahoo Finance's public chart endpoint (unofficial, no API key; quotes may be delayed).
/// Swap this type out if you'd rather use another source: the board only sees the "st" payload.
final class StockService {
    static let maxTickers = 6
    private let refreshEvery: TimeInterval = 60
    private static let userAgent = "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) MacBuddy"

    private let lock = NSLock()
    private var payload: [String: Any]?
    private var payloadKey = ""
    private var fetchingKey: String?
    private var nextFetch = Date.distantPast
    private let alerts: StockAlerts

    init(alerts: StockAlerts) { self.alerts = alerts }

    /// Yahoo's symbol search (the same one as the search box on its website).
    static func search(_ query: String) async throws -> [Ticker] {
        var c = URLComponents(string: "https://query1.finance.yahoo.com/v1/finance/search")!
        c.queryItems = [.init(name: "q", value: query), .init(name: "quotesCount", value: "8"),
                        .init(name: "newsCount", value: "0")]
        var req = URLRequest(url: c.url!)
        req.setValue(userAgent, forHTTPHeaderField: "User-Agent")
        let (data, _) = try await URLSession.shared.data(for: req)
        let obj = try JSONSerialization.jsonObject(with: data) as? [String: Any]
        return (obj?["quotes"] as? [[String: Any]] ?? []).compactMap { q in
            guard let sym = q["symbol"] as? String else { return nil }
            let name = (q["shortname"] as? String) ?? (q["longname"] as? String) ?? sym
            let exch = [q["exchDisp"] as? String, q["typeDisp"] as? String].compactMap { $0 }.joined(separator: " · ")
            return Ticker(symbol: sym, name: name, exchange: exch)
        }
    }

    /// The latest prices for these tickers, or nil while the first fetch is loading.
    func current(_ tickers: [Ticker]) -> [String: Any]? {
        guard !tickers.isEmpty else { return nil }
        let key = tickers.map { $0.symbol + "\($0.lines ?? [])" }.joined(separator: ";")  // new lines refetch
        lock.lock()
        defer { lock.unlock() }
        if fetchingKey == nil && (key != payloadKey || Date() >= nextFetch) {
            fetchingKey = key
            DispatchQueue.global(qos: .utility).async { self.fetch(tickers, key) }
        }
        return key == payloadKey ? payload : nil
    }

    private func fetch(_ tickers: [Ticker], _ key: String) {
        let out = tickers.compactMap(Self.quote)
        alerts.check(tickers, out)
        lock.lock()
        fetchingKey = nil
        if !out.isEmpty {
            payload = ["up": Int(Date().timeIntervalSince1970), "s": out]
            payloadKey = key
        }
        nextFetch = Date().addingTimeInterval(out.isEmpty ? 30 : refreshEvery)
        lock.unlock()
    }

    private static func quote(_ t: Ticker) -> [String: Any]? {
        let sym = t.symbol.addingPercentEncoding(withAllowedCharacters: .urlPathAllowed) ?? t.symbol
        guard let url = URL(string: "https://query1.finance.yahoo.com/v8/finance/chart/\(sym)?range=1d&interval=5m"),
              let data = get(url),
              let o = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let r = ((o["chart"] as? [String: Any])?["result"] as? [[String: Any]])?.first,
              let m = r["meta"] as? [String: Any],
              let price = m["regularMarketPrice"] as? Double else { return nil }

        func num(_ k: String) -> Double { m[k] as? Double ?? 0 }
        let prev = (m["chartPreviousClose"] as? Double) ?? (m["previousClose"] as? Double) ?? price
        let times = (r["timestamp"] as? [Any] ?? []).map { ($0 as? Int) ?? 0 }
        let closes = (((r["indicators"] as? [String: Any])?["quote"] as? [[String: Any]])?.first?["close"] as? [Any] ?? [])
            .map { $0 as? Double }

        // Session of the chart: the last trading period (for crypto, the 24 h the chart covers)
        var start = times.first ?? 0, end = times.last ?? 0
        if let periods = m["tradingPeriods"] as? [[[String: Any]]], let p = periods.last?.last,
           let s = p["start"] as? Int, let e = p["end"] as? Int {
            start = s
            end = e
        }
        let now = Int(Date().timeIntervalSince1970)
        var open = false
        if let reg = (m["currentTradingPeriod"] as? [String: Any])?["regular"] as? [String: Any],
           let s = reg["start"] as? Int, let e = reg["end"] as? Int {
            open = now >= s && now < e
        }
        if (m["instrumentType"] as? String) == "CRYPTOCURRENCY" { open = true }

        // Up to 48 points, keeping each point's place in the session so a half day draws half the width
        var pts: [(Int, Double)] = []
        for (i, c) in closes.enumerated() where i < times.count { if let c { pts.append((times[i], c)) } }
        let step = max(1, Int((Double(pts.count) / 48).rounded(.up)))
        var graph: [Double] = []
        var i = 0
        while i < pts.count {
            graph.append(pts[i].1)
            i += step
        }
        if let last = pts.last, (pts.count - 1) % step != 0 { graph.append(last.1) }
        let lastT = pts.last?.0 ?? start
        let frac = end > start ? min(1, max(0.02, Double(lastT - start) / Double(end - start))) : 1

        let dp = m["priceHint"] as? Int ?? 2
        var out: [String: Any] = [
            "s": t.symbol, "n": t.name, "x": (m["fullExchangeName"] as? String) ?? t.exchange,
            "cur": (m["currency"] as? String) ?? "",
            "p": price, "pc": prev, "hi": num("regularMarketDayHigh"), "lo": num("regularMarketDayLow"),
            "h52": num("fiftyTwoWeekHigh"), "l52": num("fiftyTwoWeekLow"),
            "v": num("regularMarketVolume"), "t": m["regularMarketTime"] as? Int ?? 0,
            "o": open, "dp": dp, "ts": start, "te": end, "fr": round2(frac),
            "g": graph.map { rounded($0, dp) },
        ]
        if let l = t.lines, !l.isEmpty { out["ln"] = l }  // price lines, drawn on the chart
        return out
    }

    private static func rounded(_ v: Double, _ dp: Int) -> Double {
        let f = pow(10, Double(min(max(dp, 2), 6)))
        return (v * f).rounded() / f
    }

    private static func get(_ url: URL) -> Data? {
        var result: Data?
        let done = DispatchSemaphore(value: 0)
        var req = URLRequest(url: url)
        req.timeoutInterval = 15
        req.setValue(userAgent, forHTTPHeaderField: "User-Agent")
        URLSession.shared.dataTask(with: req) { data, resp, _ in
            if (resp as? HTTPURLResponse)?.statusCode == 200 { result = data }
            done.signal()
        }.resume()
        done.wait()
        return result
    }
}
