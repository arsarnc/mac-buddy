import CoreLocation

/// The Mac's current place (Location Services, from nearby Wi-Fi) for the Weather page, when
/// "Use my current location" is on. Coordinates are rounded to 0.01° (about 1 km) before they
/// leave this class, and are never saved.
final class LocationService: NSObject, CLLocationManagerDelegate {
    static let shared = LocationService()

    enum Status { case off, asking, denied, locating, ok }

    private let manager = CLLocationManager()
    private let geocoder = CLGeocoder()
    private let lock = NSLock()
    private var _city: City?
    private var _status: Status = .off
    private var timer: Timer?
    private var lastPlace: CLLocation?

    /// Called on the main thread when the status or place changes (for Settings).
    var onChange: (() -> Void)?

    var city: City? { lock.lock(); defer { lock.unlock() }; return _city }
    var status: Status { lock.lock(); defer { lock.unlock() }; return _status }

    private override init() {
        super.init()
        manager.delegate = self
        manager.desiredAccuracy = kCLLocationAccuracyKilometer
    }

    /// Turns location on or off. Safe from any thread.
    func setEnabled(_ on: Bool) {
        DispatchQueue.main.async {
            if on {
                guard self.timer == nil else { return }
                self.timer = Timer.scheduledTimer(withTimeInterval: 15 * 60, repeats: true) { [weak self] _ in
                    self?.manager.requestLocation()
                }
                self.start()
            } else {
                guard self.timer != nil else { return }
                self.timer?.invalidate()
                self.timer = nil
                self.manager.stopUpdatingLocation()
                self.set(nil, .off)
            }
        }
    }

    private func start() {
        switch manager.authorizationStatus {
        case .notDetermined:
            set(_city, .asking)
            manager.requestWhenInUseAuthorization()
        case .denied, .restricted:
            set(nil, .denied)
        default:
            if _city == nil { set(nil, .locating) }
            manager.requestLocation()
        }
    }

    private func set(_ city: City?, _ status: Status) {
        lock.lock()
        _city = city
        _status = status
        lock.unlock()
        onChange?()
    }

    func locationManagerDidChangeAuthorization(_ m: CLLocationManager) {
        if timer != nil { start() }
    }

    func locationManager(_ m: CLLocationManager, didUpdateLocations locations: [CLLocation]) {
        guard timer != nil, let loc = locations.last else { return }
        let lat = (loc.coordinate.latitude * 100).rounded() / 100
        let lon = (loc.coordinate.longitude * 100).rounded() / 100
        // Same place as last time: keep the name, skip the geocoder
        if let last = lastPlace, let c = _city, last.distance(from: loc) < 1000 {
            set(City(name: c.name, detail: c.detail, lat: lat, lon: lon, current: true), .ok)
            return
        }
        lastPlace = loc
        geocoder.reverseGeocodeLocation(loc, preferredLocale: Locale(identifier: "en_US")) { [weak self] marks, _ in
            DispatchQueue.main.async {
                guard let self, self.timer != nil else { return }
                let p = marks?.first
                let name = p?.locality ?? p?.subAdministrativeArea ?? p?.administrativeArea ?? "Current location"
                let detail = [p?.subLocality, p?.country].compactMap { $0 }.joined(separator: ", ")
                self.set(City(name: name, detail: detail, lat: lat, lon: lon, current: true), .ok)
            }
        }
    }

    func locationManager(_ m: CLLocationManager, didFailWithError error: Error) {
        if (error as? CLError)?.code == .denied { set(nil, .denied) }
        // otherwise keep the last place; the timer tries again
    }
}
