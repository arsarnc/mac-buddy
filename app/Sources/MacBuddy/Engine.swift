import AppKit
import Foundation

/// Finds the board on USB and sends it one JSON line of stats per second, on its own thread.
final class Engine: ObservableObject {
    enum State: Equatable {
        case waiting            // no board on USB or Bluetooth
        case noFirmware(String) // a board (port path) that doesn't answer as Mac Buddy
        case connected(String)  // USB port name, or "Bluetooth"
        case busy(String)       // taking screenshots, installing firmware, etc.
    }

    enum FirmwareJob { case install, erase }

    @Published private(set) var state: State = .waiting
    @Published private(set) var lastMessage: String?
    /// Total CPU % for the menu bar icon. Kept apart from the engine's own @Published values: it changes
    /// every second, and anything watching the engine (the menu) would be rebuilt each time, closing
    /// an open submenu.
    let meter = CPUMeter()
    @Published private(set) var boardVersion: String?  // firmware version the board reported
    @Published private(set) var flashProgress: Double?  // 0...1 while installing / erasing
    @Published private(set) var stockAlerts = 0  // price-line alerts not dismissed yet
    let alerts = StockAlerts()

    var needsAttention: Bool {
        switch state {
        case .waiting, .noFirmware: return true
        default: return false
        }
    }

    private let lock = NSLock()
    private var shotWanted = false
    private var job: FirmwareJob?
    private var goPage: Int?  // "Show on Board" from the menu
    private var signalSource: DispatchSourceSignal?

    func start() {
        alerts.onChange = { [weak self] n in if self?.stockAlerts != n { self?.stockAlerts = n } }
        let t = Thread { [weak self] in self?.run() }
        t.name = "MacBuddy sender"
        t.qualityOfService = .utility
        t.start()
        // `kill -USR1` (mac/screenshot.sh) also asks for screenshots
        signal(SIGUSR1, SIG_IGN)
        let src = DispatchSource.makeSignalSource(signal: SIGUSR1, queue: .main)
        src.setEventHandler { [weak self] in self?.requestScreenshots() }
        src.resume()
        signalSource = src
    }

    func requestScreenshots() {
        lock.lock()
        shotWanted = true
        lock.unlock()
    }

    /// Install the bundled firmware on the board, or erase it (runs on the sender thread).
    func request(_ j: FirmwareJob) {
        lock.lock()
        job = j
        lock.unlock()
    }

    /// Switches the board to a main page (its code).
    func show(page code: Int) {
        lock.lock()
        goPage = code
        lock.unlock()
    }

    private func takeGo() -> Int? {
        lock.lock()
        defer { lock.unlock() }
        let g = goPage
        goPage = nil
        return g
    }

    private func takeJob() -> FirmwareJob? {
        lock.lock()
        defer { lock.unlock() }
        let j = job
        job = nil
        return j
    }

    private func setProgress(_ p: Double?, _ text: String? = nil) {
        DispatchQueue.main.async {
            self.flashProgress = p
            if let text { self.state = .busy(text) }
        }
    }

    /// Asks the board who it is: Mac Buddy firmware answers "MACBUDDY <version>".
    private func handshake(_ p: BoardLink) -> String? {
        for _ in 0..<3 {
            p.drainInput()
            guard (try? p.write("HELLO\n")) != nil else { return nil }
            if let line = p.readLine(prefix: "MACBUDDY ", timeout: 0.8) {
                return String(line.dropFirst(9)).trimmingCharacters(in: .whitespaces)
            }
        }
        return nil
    }

    private func runJob(_ j: FirmwareJob, _ path: String) {
        let name = j == .install ? "Installing firmware" : "Erasing firmware"
        setProgress(0, name + "…")
        var result: String
        do {
            let p = try SerialPort(path: path)
            defer { p.close() }
            let f = Flasher(port: p) { frac, text in self.setProgress(frac, "\(name): \(text)") }
            if j == .install {
                guard let url = Flasher.bundledImage, let image = try? Data(contentsOf: url) else {
                    throw Flasher.Failure.noImage
                }
                try f.install(image)
                result = "Firmware \(Flasher.bundledVersion ?? "") installed"
            } else {
                try f.erase()
                result = "Firmware erased"
            }
        } catch {
            result = "\(name) failed: \(error.localizedDescription)"
        }
        DispatchQueue.main.async {
            self.flashProgress = nil
            self.boardVersion = nil
            self.lastMessage = result
            self.state = .waiting
        }
        Thread.sleep(forTimeInterval: 2)  // let the board boot before saying HELLO
    }

    private func takeShotRequest() -> Bool {
        lock.lock()
        defer { lock.unlock() }
        let w = shotWanted
        shotWanted = false
        return w
    }

    private func publish(_ s: State, _ message: String? = nil) {
        dlog("state \(s) \(message ?? "")")
        DispatchQueue.main.async {
            if self.state != s { self.state = s }
            if let message { self.lastMessage = message }
        }
    }

    // MARK: - Sender loop

    private func run() {
        let cpu = CPUSampler()
        let temps = TempReader()
        let claude = ClaudeUsage()
        let weather = WeatherService()
        let stocks = StockService(alerts: alerts)
        let calendar = CalendarService()
        let nowPlaying = NowPlayingService()
        nowPlaying.start()
        var artSent: UInt32?   // artwork last sent; resent only when the board asks ("ARTNEED <id>")
        var input: [UInt8] = []  // lines from the board ("NP next", ...)
        let host = computerName()
        _ = cpu.sample()
        var topCpu: [[Any]] = [], topMem: [[Any]] = []
        var net = (name: "", kind: "", ip: "")
        var about: [String: Any] = [:]
        var aboutLoading = false
        let aboutLock = NSLock()
        var lastNet = networkBytes(), lastT = Date().timeIntervalSince1970
        var port: BoardLink?
        var usbPath: String?  // the USB port in use (nil on Bluetooth)
        let ble = BluetoothBoard.shared
        var tick = 0
        var lastFound: String?             // last USB port seen, with or without Mac Buddy firmware
        var notBuddy: [String: Date] = [:]  // ports that didn't answer HELLO, and when to ask again

        while true {
            Thread.sleep(forTimeInterval: 1)
            if let j = takeJob() {
                let path = usbPath ?? lastFound ?? SerialPort.findBoard()
                port?.close()
                port = nil
                usbPath = nil
                if let path { runJob(j, path) } else { publish(.waiting, "No board on USB") }
                notBuddy.removeAll()
                continue
            }
            let link = BoardConfig.current
            let wantBLE = link.useBluetooth
            let bleOnly = !link.useUSB  // the cable (if any) only powers the board
            ble.setEnabled(wantBLE)
            if usbPath != nil, bleOnly {  // just switched to Bluetooth only
                port?.close()
                port = nil
                usbPath = nil
            }
            if port === ble, !wantBLE { port = nil }
            if port === ble, !ble.isReady { port = nil }
            // On Bluetooth, switch to USB when the board is plugged in (checked every few seconds)
            if port === ble, tick % 5 == 0, !bleOnly {
                for path in SerialPort.candidates() where (notBuddy[path] ?? .distantPast) < Date() {
                    guard let p = try? SerialPort(path: path) else { continue }
                    if let v = handshake(p) {
                        port = p
                        usbPath = path
                        DispatchQueue.main.async { self.boardVersion = v }
                        publish(.connected(p.name))
                        break
                    }
                    p.close()
                    notBuddy[path] = Date().addingTimeInterval(30)
                }
            }
            if port == nil {
                let paths = bleOnly ? [] : SerialPort.candidates()
                notBuddy = notBuddy.filter { paths.contains($0.key) }
                for path in paths where (notBuddy[path] ?? .distantPast) < Date() {
                    guard let p = try? SerialPort(path: path) else { continue }
                    if let v = handshake(p) {
                        port = p
                        usbPath = path
                        DispatchQueue.main.async { self.boardVersion = v }
                        publish(.connected(p.name))
                        break
                    }
                    p.close()
                    notBuddy[path] = Date().addingTimeInterval(3)  // ask again soon (it may still be booting)
                }
                lastFound = usbPath ?? paths.first
                if port == nil, wantBLE, ble.isReady, let v = handshake(ble) {
                    port = ble
                    DispatchQueue.main.async { self.boardVersion = v }
                    publish(.connected(ble.name))
                }
                if port == nil {
                    if let f = paths.first { publish(.noFirmware(f)) } else { publish(.waiting) }
                    continue
                }
            }
            guard let p = port else { continue }
            let cfg = BoardConfig.current

            let now = Date().timeIntervalSince1970
            let nb = networkBytes()
            let dt = max(now - lastT, 0.001)
            let rx = Double(nb.rx &- lastNet.rx) / dt, tx = Double(nb.tx &- lastNet.tx) / dt
            lastNet = nb
            lastT = now

            let c = cpu.sample()
            let pct = Int(c.total.rounded())
            DispatchQueue.main.async { if self.meter.cpu != pct { self.meter.cpu = pct } }
            let mem = MemoryStats.read()
            let gpu = GPUStats.read()
            let disk = diskUsage()
            let bat = Battery.read()
            let temp = temps.cpuTemp()
            if tick % 2 == 0 { (topCpu, topMem) = topProcesses() }
            if tick % 10 == 0 { net = networkInfo() }
            if tick % 300 == 0 && !aboutLoading {  // system_profiler is slow: refresh in the background
                aboutLoading = true
                DispatchQueue.global(qos: .utility).async {
                    let info = macInfo()
                    aboutLock.lock()
                    about = info
                    aboutLoading = false
                    aboutLock.unlock()
                }
            }

            var msg: [String: Any] = [
                "mac": 1,
                "host": cfg.anonymize ? "MacBook" : host,
                "cpu": round1(c.total), "cu": Int(c.user.rounded()), "cs": Int(c.system.rounded()),
                "cores": c.cores, "pc": cpu.performanceCores, "la": loadAverage(),
                "tc": topCpu, "tm": topMem,
                "tmp": temp.map(round1) ?? -1,
                "gpu": gpu.busy, "gR": gpu.renderer, "gT": gpu.tiler, "gpuM": gpu.memInUse, "gA": gpu.memAlloc,
                "ram": round1(mem.used * 100 / max(mem.total, 1)),
                "ramU": round1(mem.used / GiB), "ramT": Int((mem.total / GiB).rounded()),
                "mp": mem.pressure, "mpl": mem.level,
                "mApp": mem.app, "mWir": mem.wired, "mCmp": mem.compressed, "mCac": mem.cached,
                "swp": mem.swapUsed, "swT": mem.swapTotal,
                "rx": Int(rx.rounded()), "tx": Int(tx.rounded()),
                "rxT": round2(Double(nb.rx) / 1e9), "txT": round2(Double(nb.tx) / 1e9),
                "bat": bat.percent, "chg": bat.charging, "ac": bat.onAC,
                "dU": disk.used, "dT": disk.total,
                "cfg": cfg.json,
                "t": Int(now), "tz": TimeZone.current.secondsFromGMT(),
            ]
            if tick % 10 == 0 {
                msg["if"] = net.name
                msg["it"] = net.kind
                msg["ip"] = cfg.anonymize && !net.ip.isEmpty ? "192.168.1.42" : net.ip
                msg["cl"] = claude.summary(anonymize: cfg.anonymize)
            }
            LocationService.shared.setEnabled(cfg.useLocation && cfg.pages.contains(2))
            var cities = cfg.cities
            if cfg.useLocation, var here = LocationService.shared.city {
                if cfg.anonymize { here.name = "Current location" }
                cities = Array(([here] + cities).prefix(WeatherService.maxCities))
            }
            if tick % 10 == 3, let wx = weather.current(cities: cities, fahrenheit: cfg.fahrenheit) {
                msg["wx"] = wx
            }
            let (np, art) = nowPlaying.current()
            msg["np"] = np.app.isEmpty ? ["a": ""] as [String: Any] : [
                "a": np.app == "Music" ? "Apple Music" : np.app, "pl": np.playing,
                "t": clipUTF8(np.title, 63), "ar": clipUTF8(np.artist, 47), "al": clipUTF8(np.album, 47),
                "d": Int(np.duration.rounded()), "p": round1(np.position), "ai": Int(art?.id ?? 0),
            ]
            if let g = takeGo() { msg["go"] = g }
            if let (a, n) = alerts.first() { msg["al"] = StockAlerts.payload(a, count: n) }
            if tick % 10 == 9, cfg.pages.contains(5), let cal = calendar.current(anonymize: cfg.anonymize) {
                msg["cal"] = cal
            }
            if tick % 10 == 7, let st = stocks.current(cfg.tickers) { msg["st"] = st }
            if tick % 10 == 5 {
                aboutLock.lock()
                if !about.isEmpty { msg["info"] = about }
                aboutLock.unlock()
            }
            tick += 1

            do {
                let line = JSON.encode(msg) + "\n"
                if let dump = ProcessInfo.processInfo.environment["MAC_BUDDY_DUMP"] {  // debugging: copy lines to a file
                    try? line.write(toFile: dump, atomically: true, encoding: .utf8)
                }
                let t0 = Date()
                try p.write(line)
                dlog("line \(line.utf8.count) B in \(Int(Date().timeIntervalSince(t0) * 1000)) ms")
                // Artwork (raw RGB565) when the track changes, or when the board asks for it
                if cfg.pages.contains(4), let art, artSent != art.id {
                    let n = NowPlayingService.artSize
                    try p.write("ART \(art.id) \(n) \(n) \(art.data.count)\n")
                    // 4 KB at a time, each acknowledged, so the board's receive buffer never overflows
                    var sent = 0
                    while sent < art.data.count {
                        let end = min(sent + 4096, art.data.count)
                        try p.write(art.data.subdata(in: sent..<end))
                        guard let ack = p.readLine(prefix: "ARTACK ", timeout: 1.5) else { dlog("no ARTACK at \(end)"); break }
                        dlog(ack)
                        sent = end
                    }
                    if let dump = ProcessInfo.processInfo.environment["MAC_BUDDY_DUMP"] {  // debugging
                        let sum = art.data.reduce(UInt32(0)) { $0 &+ UInt32($1) }
                        try? "sent \(sent) of \(art.data.count) sum \(sum)\n".write(toFile: dump + ".sent", atomically: true, encoding: .utf8)
                    }
                    artSent = art.id  // if it didn't arrive, the board asks again
                }
                // The board's buttons; everything else it prints is log output
                input += p.readAvailable()
                while let nl = input.firstIndex(of: 10) {
                    let l = String(decoding: input[..<nl], as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines)  // the board ends lines with \r\n
                    input.removeSubrange(...nl)
                    if l.hasPrefix("NP ") { nowPlaying.command(String(l.dropFirst(3))) }
                    if l.hasPrefix("ALERTOK "), let id = UInt32(l.dropFirst(8)) { alerts.dismiss(id) }
                    if l.hasPrefix("ARTNEED ") { artSent = nil }  // board restarted or missed it
                    if let dump = ProcessInfo.processInfo.environment["MAC_BUDDY_DUMP"],
                       let h = FileHandle(forWritingAtPath: dump + ".board") ?? {
                           FileManager.default.createFile(atPath: dump + ".board", contents: nil)
                           return FileHandle(forWritingAtPath: dump + ".board")
                       }() {
                        h.seekToEndOfFile()
                        h.write(Data((l + "\n").utf8))
                        h.closeFile()
                    }
                }
                if input.count > 4096 { input.removeAll() }
                if takeShotRequest() {
                    guard let usb = p as? SerialPort else {
                        publish(.connected(p.name), "Screenshots need the USB cable")
                        continue
                    }
                    publish(.busy("Taking screenshots…"))
                    let result = Screenshots.take(usb)
                    let text = result.error.map { "Screenshots: \($0)" }
                        ?? "Saved \(result.saved.count) screenshots to Pictures/Mac Buddy"
                    try? (result.saved.map(\.path).joined(separator: "\n"))
                        .write(to: Screenshots.folder.appendingPathComponent(".done"), atomically: true, encoding: .utf8)
                    publish(.connected(p.name), text)
                }
            } catch {
                dlog("write failed: \(error)")
                p.close()
                port = nil
                usbPath = nil
                DispatchQueue.main.async { self.boardVersion = nil }
                publish(.waiting, "Board disconnected")
            }
        }
    }
}

final class CPUMeter: ObservableObject {
    @Published var cpu = 0
}
