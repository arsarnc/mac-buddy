import Foundation

/// A place picked in Settings (from Open-Meteo's geocoding search).
struct City: Codable, Hashable, Identifiable {
    var name: String
    var detail: String  // "Chiang Mai, Thailand"
    var lat: Double
    var lon: Double
    var current: Bool? = nil  // the Mac's current location (not saved)

    var id: String { String(format: "%.3f,%.3f", lat, lon) }

    /// Open-Meteo geocoding: free, no API key.
    static func search(_ query: String) async throws -> [City] {
        var c = URLComponents(string: "https://geocoding-api.open-meteo.com/v1/search")!
        c.queryItems = [.init(name: "name", value: query), .init(name: "count", value: "8"),
                        .init(name: "language", value: "en"), .init(name: "format", value: "json")]
        let (data, _) = try await URLSession.shared.data(from: c.url!)
        let obj = try JSONSerialization.jsonObject(with: data) as? [String: Any]
        let results = obj?["results"] as? [[String: Any]] ?? []
        return results.compactMap { r in
            guard let name = r["name"] as? String, let lat = r["latitude"] as? Double,
                  let lon = r["longitude"] as? Double else { return nil }
            var parts: [String] = []
            if let a = r["admin1"] as? String, a != name { parts.append(a) }
            if let country = r["country"] as? String { parts.append(country) }
            return City(name: name, detail: parts.joined(separator: ", "), lat: lat, lon: lon)
        }
    }
}

/// Fetches forecasts from Open-Meteo (free, no API key) every 15 minutes and keeps the latest
/// as the board's "wx" payload. Called from the sender thread; network work runs in the background.
final class WeatherService {
    static let maxCities = 8
    private let refreshEvery: TimeInterval = 15 * 60

    private let lock = NSLock()
    private var payload: [String: Any]?
    private var payloadKey = ""
    private var fetchingKey: String?
    private var nextFetch = Date.distantPast

    /// The latest forecast for these settings, or nil while the first one is loading.
    func current(cities: [City], fahrenheit: Bool) -> [String: Any]? {
        guard !cities.isEmpty else { return nil }
        let key = cities.map { $0.id + $0.name }.joined(separator: ";") + (fahrenheit ? "F" : "C")
        lock.lock()
        defer { lock.unlock() }
        if fetchingKey == nil && (key != payloadKey || Date() >= nextFetch) {
            fetchingKey = key
            DispatchQueue.global(qos: .utility).async { self.fetch(cities, fahrenheit, key) }
        }
        return key == payloadKey ? payload : nil
    }

    private func fetch(_ cities: [City], _ fahrenheit: Bool, _ key: String) {
        var out: [[String: Any]] = []
        for city in cities {
            if let c = Self.forecast(city, fahrenheit) { out.append(c) }
        }
        lock.lock()
        fetchingKey = nil
        if out.isEmpty {
            nextFetch = Date().addingTimeInterval(60)  // offline: try again in a minute
        } else {
            payload = ["u": fahrenheit ? "F" : "C", "wu": fahrenheit ? "mph" : "km/h",
                       "up": Int(Date().timeIntervalSince1970), "c": out]
            payloadKey = key
            nextFetch = Date().addingTimeInterval(out.count == cities.count ? refreshEvery : 60)
        }
        lock.unlock()
    }

    private static func forecast(_ city: City, _ fahrenheit: Bool) -> [String: Any]? {
        var c = URLComponents(string: "https://api.open-meteo.com/v1/forecast")!
        c.queryItems = [
            .init(name: "latitude", value: String(city.lat)), .init(name: "longitude", value: String(city.lon)),
            .init(name: "current",
                  value: "temperature_2m,apparent_temperature,relative_humidity_2m,weather_code,wind_speed_10m,is_day"),
            .init(name: "hourly", value: "temperature_2m,precipitation_probability"),
            .init(name: "daily", value: "weather_code,temperature_2m_max,temperature_2m_min,"
                + "precipitation_probability_max,sunrise,sunset"),
            .init(name: "timezone", value: "auto"), .init(name: "forecast_days", value: "5"),
            .init(name: "forecast_hours", value: "24"),
            .init(name: "temperature_unit", value: fahrenheit ? "fahrenheit" : "celsius"),
            .init(name: "wind_speed_unit", value: fahrenheit ? "mph" : "kmh"),
        ]
        guard let url = c.url, let data = get(url),
              let o = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let cur = o["current"] as? [String: Any], let hourly = o["hourly"] as? [String: Any],
              let daily = o["daily"] as? [String: Any] else { return nil }

        func nums(_ d: [String: Any], _ k: String) -> [Double] { (d[k] as? [Any] ?? []).map { ($0 as? Double) ?? 0 } }
        func strs(_ d: [String: Any], _ k: String) -> [String] { d[k] as? [String] ?? [] }
        func hhmm(_ iso: String?) -> String { iso.map { String($0.suffix(5)) } ?? "" }  // "2026-12-14T06:31"

        let hiD = nums(daily, "temperature_2m_max"), loD = nums(daily, "temperature_2m_min")
        let codeD = nums(daily, "weather_code"), rainD = nums(daily, "precipitation_probability_max")
        var days: [[Any]] = []
        for i in 0..<min(5, hiD.count, loD.count, codeD.count) {
            days.append([Int(codeD[i]), Int(hiD[i].rounded()), Int(loD[i].rounded()),
                         Int(i < rainD.count ? rainD[i] : 0)])
        }
        let hourTimes = strs(hourly, "time"), dayTimes = strs(daily, "time")
        let firstHour = hourTimes.first.flatMap { Int($0.dropFirst(11).prefix(2)) } ?? 0
        var weekday = 0
        let ymd = (dayTimes.first ?? "").split(separator: "-").compactMap { Int($0) }  // "2026-12-14"
        if ymd.count == 3 {  // fixed Gregorian calendar: the Mac's own may be Buddhist, Japanese, ...
            var cal = Calendar(identifier: .gregorian)
            cal.timeZone = TimeZone(identifier: "UTC")!
            if let date = cal.date(from: DateComponents(year: ymd[0], month: ymd[1], day: ymd[2])) {
                weekday = cal.component(.weekday, from: date) - 1  // 0 = Sunday
            }
        }
        var out: [String: Any] = [
            "n": city.name,
            "cur": city.current == true,
            "tz": o["utc_offset_seconds"] as? Int ?? 0,  // for the Clock page's world clocks
            "t": round1(cur["temperature_2m"] as? Double ?? 0),
            "f": round1(cur["apparent_temperature"] as? Double ?? 0),
            "c": cur["weather_code"] as? Int ?? 0,
            "d": (cur["is_day"] as? Int ?? 1) == 1,
            "hm": cur["relative_humidity_2m"] as? Int ?? 0,
            "w": round1(cur["wind_speed_10m"] as? Double ?? 0),
            "sr": hhmm(strs(daily, "sunrise").first), "ss": hhmm(strs(daily, "sunset").first),
            "h0": firstHour,
            "ht": nums(hourly, "temperature_2m").prefix(24).map { round1($0) },
            "hp": nums(hourly, "precipitation_probability").prefix(24).map { Int($0) },
            "dy": days, "wd": weekday,
        ]
        if let aq = airQuality(city) {
            out["aq"] = aq.aqi
            out["pm"] = aq.pm25
        }
        return out
    }

    /// Open-Meteo Air Quality (CAMS model, free, no key): US AQI and PM2.5 in µg/m³.
    private static func airQuality(_ city: City) -> (aqi: Int, pm25: Double)? {
        var c = URLComponents(string: "https://air-quality-api.open-meteo.com/v1/air-quality")!
        c.queryItems = [.init(name: "latitude", value: String(city.lat)),
                        .init(name: "longitude", value: String(city.lon)),
                        .init(name: "current", value: "us_aqi,pm2_5")]
        guard let url = c.url, let data = get(url),
              let o = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let cur = o["current"] as? [String: Any], let aqi = cur["us_aqi"] as? Int else { return nil }
        return (aqi, round1(cur["pm2_5"] as? Double ?? 0))
    }

    /// Blocking GET with a short timeout (runs on a background queue).
    private static func get(_ url: URL) -> Data? {
        var result: Data?
        let done = DispatchSemaphore(value: 0)
        var req = URLRequest(url: url)
        req.timeoutInterval = 15
        URLSession.shared.dataTask(with: req) { data, resp, _ in
            if (resp as? HTTPURLResponse)?.statusCode == 200 { result = data }
            done.signal()
        }.resume()
        done.wait()
        return result
    }
}
