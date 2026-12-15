import Foundation

/// Watches the price lines set in Settings and raises an alert when a price crosses one.
///
/// Not alerting twice for the same move:
/// - A line remembers which side of it the price was on (saved, so restarting the app doesn't
///   re-alert). The first price seen only sets the side.
/// - The price has to clear the line by a small dead band (0.1%) to count as having crossed,
///   so a price hovering on the line doesn't flip back and forth.
/// - After an alert, the same line stays quiet for 15 minutes (the side is still tracked).
/// - One pending alert per line: a newer crossing replaces the older one.
final class StockAlerts {
    struct Alert {
        let id: UInt32
        let key: String
        let symbol, name, currency: String
        let line, price: Double
        let up: Bool  // crossed above (true) or below (false)
        let decimals: Int
        let time: Date
    }

    static let deadBand = 0.001
    static let quietFor: TimeInterval = 15 * 60
    private static let sidesKey = "stockLineSides"

    private let lock = NSLock()
    private var sides: [String: Int]  // "SYM|line" -> 1 above, -1 below
    private var lastAlert: [String: Date] = [:]
    private var pending: [Alert] = []
    private var nextID = UInt32(Date().timeIntervalSince1970) & 0xffffff  // differs from the last run's

    /// Called on the main queue when the pending list changes (for the menu).
    var onChange: ((Int) -> Void)?

    init() {
        sides = UserDefaults.standard.dictionary(forKey: Self.sidesKey) as? [String: Int] ?? [:]
    }

    static func key(_ symbol: String, _ line: Double) -> String { "\(symbol)|\(line)" }

    /// New quotes (the "st" entries) for the tickers in Settings.
    func check(_ tickers: [Ticker], _ quotes: [[String: Any]]) {
        lock.lock()
        var live = Set<String>()
        var raised = false
        for t in tickers {
            guard let q = quotes.first(where: { $0["s"] as? String == t.symbol }),
                  let price = q["p"] as? Double, price > 0 else {
                for l in t.lines ?? [] { live.insert(Self.key(t.symbol, l)) }  // no price this time: keep the side
                continue
            }
            for line in t.lines ?? [] where line > 0 {
                let k = Self.key(t.symbol, line)
                live.insert(k)
                let side = price > line * (1 + Self.deadBand) ? 1 : price < line * (1 - Self.deadBand) ? -1 : 0
                guard side != 0 else { continue }  // on the line: wait until it clearly moves off it
                let was = sides[k]
                sides[k] = side
                guard let was, was != side else { continue }
                if let last = lastAlert[k], Date().timeIntervalSince(last) < Self.quietFor { continue }
                lastAlert[k] = Date()
                nextID &+= 1
                pending.removeAll { $0.key == k }
                pending.append(Alert(id: nextID, key: k, symbol: t.symbol, name: t.name,
                                     currency: q["cur"] as? String ?? "", line: line, price: price, up: side > 0,
                                     decimals: q["dp"] as? Int ?? 2, time: Date()))
                raised = true
            }
        }
        // Lines that were removed in Settings: forget them
        sides = sides.filter { live.contains($0.key) }
        pending.removeAll { !live.contains($0.key) }
        if pending.count > 8 { pending.removeFirst(pending.count - 8) }
        UserDefaults.standard.set(sides, forKey: Self.sidesKey)
        let n = pending.count
        lock.unlock()
        if raised { dlog("stock alert raised, \(n) pending") }
        DispatchQueue.main.async { self.onChange?(n) }
    }

    /// The alert the board should show (oldest first), and how many are waiting in all.
    func first() -> (Alert, Int)? {
        lock.lock()
        defer { lock.unlock() }
        return pending.first.map { ($0, pending.count) }
    }

    /// Dismissed on the board ("ALERTOK <id>") or from the menu (nil: the one showing).
    func dismiss(_ id: UInt32? = nil) {
        lock.lock()
        if let id { pending.removeAll { $0.id == id } } else if !pending.isEmpty { pending.removeFirst() }
        let n = pending.count
        lock.unlock()
        DispatchQueue.main.async { self.onChange?(n) }
    }

    func dismissAll() {
        lock.lock()
        pending.removeAll()
        lock.unlock()
        DispatchQueue.main.async { self.onChange?(0) }
    }

    /// The "al" payload for the board.
    static func payload(_ a: Alert, count: Int) -> [String: Any] {
        ["id": Int(a.id), "s": a.symbol, "n": clipUTF8(a.name, 27), "cur": a.currency, "l": a.line, "p": a.price,
         "up": a.up, "dp": a.decimals, "t": Int(a.time.timeIntervalSince1970), "c": count]
    }
}
