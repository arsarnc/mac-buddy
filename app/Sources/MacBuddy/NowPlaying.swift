import AppKit
import Foundation

/// What Apple Music or Spotify is playing, read once a second with AppleScript (the first time,
/// macOS asks "Mac Buddy wants to control Music"). Players are only asked when already running,
/// so Mac Buddy never launches them.
final class NowPlayingService {
    struct Snapshot {
        var app = ""  // "Music" / "Spotify"; empty = nothing playing
        var playing = false
        var title = "", artist = "", album = ""
        var duration = 0.0, position = 0.0
        var key = ""  // identifies the track (for artwork)
    }

    static let artSize = 200  // artwork sent to the board: 200×200 RGB565

    private static let players: [(app: String, bundle: String)] = [
        ("Music", "com.apple.Music"), ("Spotify", "com.spotify.client"),
    ]

    private let lock = NSLock()
    private var snapshot = Snapshot()
    private var art: (id: UInt32, data: Data)?
    private var artKey = ""
    private var timer: Timer?

    /// Starts polling (on the main thread: AppleScript is used from there only).
    func start() {
        DispatchQueue.main.async {
            self.timer = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { [weak self] _ in self?.poll() }
            self.poll()
        }
    }

    func current() -> (Snapshot, (id: UInt32, data: Data)?) {
        lock.lock()
        defer { lock.unlock() }
        return (snapshot, art)
    }

    /// From the board's buttons: "prev", "playpause", "next".
    func command(_ c: String) {
        let verb = ["prev": "previous track", "playpause": "playpause", "next": "next track"][c]
        guard let verb else { return }
        DispatchQueue.main.async {
            let app = self.current().0.app
            guard !app.isEmpty || c == "playpause" else { return }
            let target = app.isEmpty ? (self.running().first ?? "") : app
            guard !target.isEmpty else { return }
            _ = Self.run("tell application \"\(target)\" to \(verb)")
            self.poll()
        }
    }

    // MARK: - Polling

    private func running() -> [String] {
        let ids = Set(NSWorkspace.shared.runningApplications.compactMap(\.bundleIdentifier))
        return Self.players.filter { ids.contains($0.bundle) }.map(\.app)
    }

    private func poll() {
        // Page turned off in Settings: don't touch the players (no Automation prompt either)
        if (UserDefaults.standard.stringArray(forKey: "pagesOff") ?? []).contains("music") {
            lock.lock()
            snapshot = Snapshot()
            lock.unlock()
            return
        }
        if let test = ProcessInfo.processInfo.environment["MAC_BUDDY_TEST_ART"] {  // debugging without a player
            let s = Snapshot(app: "Music", playing: true, title: "Test Song With A Rather Long Title", artist: "Test Artist",
                             album: "Test Album", duration: 200, position: 42, key: "test:" + test)
            lock.lock()
            snapshot = s
            lock.unlock()
            if artKey != s.key {
                artKey = s.key
                let data = try? Data(contentsOf: URL(fileURLWithPath: test))
                let px = data.flatMap { Self.rgb565($0, size: Self.artSize) }
                let id = s.key.utf8.reduce(UInt32(2_166_136_261)) { ($0 ^ UInt32($1)) &* 16_777_619 }
                lock.lock()
                art = px.map { (id, $0) }
                lock.unlock()
            }
            return
        }
        var found: [Snapshot] = []
        for app in running() {
            if let s = read(app) { found.append(s) }
        }
        // A playing player wins; otherwise show the paused one
        let s = found.first { $0.playing } ?? found.first ?? Snapshot()
        lock.lock()
        snapshot = s
        lock.unlock()
        if !s.key.isEmpty && s.key != artKey {
            artKey = s.key
            loadArt(for: s)
        }
    }

    private func read(_ app: String) -> Snapshot? {
        let script = app == "Music" ? """
            tell application "Music"
              if player state is stopped then return {"stopped"}
              set t to current track
              return {player state as text, name of t, artist of t, album of t, duration of t, player position, persistent ID of t}
            end tell
            """ : """
            tell application "Spotify"
              if player state is stopped then return {"stopped"}
              set t to current track
              return {player state as text, name of t, artist of t, album of t, (duration of t) / 1000, player position, id of t}
            end tell
            """
        guard let d = Self.run(script), d.numberOfItems >= 7 else { return nil }
        func str(_ i: Int) -> String { d.atIndex(i)?.stringValue ?? "" }
        func num(_ i: Int) -> Double { d.atIndex(i)?.doubleValue ?? 0 }
        return Snapshot(app: app, playing: str(1) == "playing", title: str(2), artist: str(3), album: str(4),
                        duration: num(5), position: num(6), key: app + ":" + str(7))
    }

    private static func run(_ source: String) -> NSAppleEventDescriptor? {
        var err: NSDictionary?
        let r = NSAppleScript(source: source)?.executeAndReturnError(&err)
        return err == nil ? r : nil
    }

    // MARK: - Artwork

    private func loadArt(for s: Snapshot) {
        let key = s.key
        let id = key.utf8.reduce(UInt32(2_166_136_261)) { ($0 ^ UInt32($1)) &* 16_777_619 }  // FNV-1a
        func finish(_ imageData: Data?) {
            DispatchQueue.global(qos: .utility).async {
                let px = imageData.flatMap { Self.rgb565($0, size: Self.artSize) }
                self.lock.lock()
                if self.artKey == key { self.art = px.map { (id, $0) } }
                self.lock.unlock()
            }
        }
        if s.app == "Music" {
            finish(Self.run("tell application \"Music\" to get raw data of artwork 1 of current track")?.data)
        } else if let url = Self.run("tell application \"Spotify\" to get artwork url of current track")?
            .stringValue.flatMap(URL.init(string:)) {
            URLSession.shared.dataTask(with: url) { data, _, _ in finish(data) }.resume()
        } else {
            finish(nil)
        }
    }

    /// Any image → size×size, centre-cropped, little-endian RGB565 (the board's native format).
    static func rgb565(_ imageData: Data, size: Int) -> Data? {
        guard let src = CGImageSourceCreateWithData(imageData as CFData, nil),
              let img = CGImageSourceCreateImageAtIndex(src, 0, nil) else { return nil }
        var rgba = [UInt8](repeating: 0, count: size * size * 4)
        guard let ctx = CGContext(data: &rgba, width: size, height: size, bitsPerComponent: 8,
                                  bytesPerRow: size * 4, space: CGColorSpaceCreateDeviceRGB(),
                                  bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue) else { return nil }
        ctx.interpolationQuality = .high
        let w = Double(img.width), h = Double(img.height), scale = Double(size) / min(w, h)
        ctx.draw(img, in: CGRect(x: (Double(size) - w * scale) / 2, y: (Double(size) - h * scale) / 2,
                                 width: w * scale, height: h * scale))
        var out = Data(count: size * size * 2)
        out.withUnsafeMutableBytes { (p: UnsafeMutableRawBufferPointer) in
            for i in 0..<(size * size) {
                let r = UInt16(rgba[i * 4]), g = UInt16(rgba[i * 4 + 1]), b = UInt16(rgba[i * 4 + 2])
                let v = (r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3
                p[i * 2] = UInt8(v & 0xFF)
                p[i * 2 + 1] = UInt8(v >> 8)
            }
        }
        return out
    }
}
