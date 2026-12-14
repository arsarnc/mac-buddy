import AppKit
import EventKit

/// Today's and tomorrow's events from the Mac's Calendar (every account added there: iCloud,
/// Google, Exchange...). macOS asks for Calendar access the first time; nothing is read while
/// the page is off.
final class CalendarService {
    static let maxEvents = 10

    private let store = EKEventStore()
    private let lock = NSLock()
    private var payload: [String: Any]?
    private var lastRefresh = Date.distantPast
    private var refreshing = false
    private var asked = false

    init() {
        NotificationCenter.default.addObserver(forName: .EKEventStoreChanged, object: store, queue: nil) {
            [weak self] _ in
            self?.lock.lock()
            self?.lastRefresh = .distantPast  // calendar edited: refresh on the next tick
            self?.lock.unlock()
        }
    }

    /// The board's "cal" payload (refreshed every minute in the background), or nil before the first read.
    func current(anonymize: Bool) -> [String: Any]? {
        lock.lock()
        defer { lock.unlock() }
        if !refreshing && Date().timeIntervalSince(lastRefresh) > 60 {
            refreshing = true
            DispatchQueue.global(qos: .utility).async { self.refresh(anonymize) }
        }
        return payload
    }

    private func refresh(_ anonymize: Bool) {
        var result: [String: Any]
        let status = EKEventStore.authorizationStatus(for: .event)
        if status == .fullAccess {
            result = ["ok": 1, "ev": events(anonymize)]
        } else {
            if status == .notDetermined && !asked {
                asked = true
                store.requestFullAccessToEvents { [weak self] granted, _ in
                    if granted {
                        self?.lock.lock()
                        self?.lastRefresh = .distantPast
                        self?.lock.unlock()
                    }
                }
            }
            result = ["ok": 0, "ev": [Any]()]  // the board explains how to allow access
        }
        lock.lock()
        payload = result
        lastRefresh = Date()
        refreshing = false
        lock.unlock()
    }

    private func events(_ anonymize: Bool) -> [[Any]] {
        let cal = Calendar.current
        let now = Date()
        let start = cal.startOfDay(for: now)
        guard let end = cal.date(byAdding: .day, value: 2, to: start) else { return [] }
        let found = store.events(matching: store.predicateForEvents(withStart: start, end: end, calendars: nil))
            .filter { $0.endDate > now && $0.status != .canceled }
        // All-day events first for each day, then by time
        let ordered = found.sorted {
            let d0 = cal.startOfDay(for: max($0.startDate, start)), d1 = cal.startOfDay(for: max($1.startDate, start))
            if d0 != d1 { return d0 < d1 }
            if $0.isAllDay != $1.isAllDay { return $0.isAllDay }
            return $0.startDate < $1.startDate
        }
        return ordered.prefix(Self.maxEvents).map { e in
            [Int(e.startDate.timeIntervalSince1970), Int(e.endDate.timeIntervalSince1970), e.isAllDay,
             Self.rgb565(e.calendar?.color),
             anonymize ? "Event" : clipUTF8(e.title ?? "", 47),
             anonymize ? "" : clipUTF8(Self.shortLocation(e.location), 31)]
        }
    }

    private static func shortLocation(_ s: String?) -> String {
        guard let s, !s.isEmpty else { return "" }
        if s.hasPrefix("http") { return s.contains("zoom") ? "Zoom" : s.contains("meet.google") ? "Google Meet" : "Online" }
        return String(s.split(separator: "\n").first ?? "")
    }

    private static func rgb565(_ c: NSColor?) -> Int {
        guard let c = c?.usingColorSpace(.sRGB) else { return 0x5D5F }  // default blue
        let r = Int(c.redComponent * 255), g = Int(c.greenComponent * 255), b = Int(c.blueComponent * 255)
        return (r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3
    }
}
