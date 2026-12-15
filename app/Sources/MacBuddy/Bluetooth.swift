import CoreBluetooth
import Foundation

/// What the sender loop needs from a connection to the board: USB serial or Bluetooth.
protocol BoardLink: AnyObject {
    var name: String { get }  // shown in the menu: a USB port, or "Bluetooth"
    func write(_ data: Data, timeout: TimeInterval) throws
    func readAvailable() -> [UInt8]
    func readLine(prefix: String, timeout: TimeInterval) -> String?
    func drainInput()
    func close()
}

extension BoardLink {
    func write(_ data: Data) throws { try write(data, timeout: 2) }
    func write(_ s: String) throws { try write(Data(s.utf8), timeout: 2) }
}

extension SerialPort: BoardLink {
    var name: String { (path as NSString).lastPathComponent }
}

/// Bluetooth LE link to the board: the same lines as USB, over a UART-style GATT service.
/// The board requires an encrypted, authenticated link. The first time, macOS asks for the
/// 6-digit code the board shows; after that the two stay paired.
final class BluetoothBoard: NSObject, BoardLink, CBCentralManagerDelegate, CBPeripheralDelegate {
    static let shared = BluetoothBoard()

    enum Status: Equatable {
        case off              // the setting is off
        case denied           // no Bluetooth permission
        case radioOff         // Bluetooth is turned off on the Mac
        case searching
        case connecting
        case failed(String)   // pairing was cancelled or the code was wrong; tries again later
        case connected
    }

    private static let service = CBUUID(string: "6e400001-b5a3-f393-e0a9-4d41430b0001")
    private static let rxUUID = CBUUID(string: "6e400002-b5a3-f393-e0a9-4d41430b0001")
    private static let txUUID = CBUUID(string: "6e400003-b5a3-f393-e0a9-4d41430b0001")
    private static let savedKey = "bluetoothBoard"  // the paired board's identifier (random per Mac)

    let name = "Bluetooth"
    private let q = DispatchQueue(label: "MacBuddy.bluetooth")
    private var central: CBCentralManager?
    private var enabled = false
    private var peripheral: CBPeripheral?
    private var rx: CBCharacteristic?
    private var tx: CBCharacteristic?
    private var retryAt = Date.distantPast

    private let lock = NSLock()
    private var inbox: [UInt8] = []
    private var _status: Status = .off
    private let canSend = DispatchSemaphore(value: 0)

    /// Called on the main queue when the status changes.
    var onChange: ((Status) -> Void)?

    var status: Status {
        lock.lock()
        defer { lock.unlock() }
        return _status
    }

    var isReady: Bool { status == .connected }

    private func set(_ s: Status) {
        dlog("ble \(s)")
        lock.lock()
        let changed = _status != s
        _status = s
        lock.unlock()
        if changed { DispatchQueue.main.async { self.onChange?(s) } }
    }

    /// Turns the link on or off (the Settings toggle). Safe to call every second.
    func setEnabled(_ on: Bool) {
        q.async {
            guard on != self.enabled else {
                if on { self.tryAgainIfDue() }
                return
            }
            self.enabled = on
            if on {
                if self.central == nil {
                    self.central = CBCentralManager(delegate: self, queue: self.q)  // asks for permission once
                } else {
                    self.begin()
                }
            } else {
                self.central?.stopScan()
                if let p = self.peripheral { self.central?.cancelPeripheralConnection(p) }
                self.peripheral = nil
                self.rx = nil
                self.tx = nil
                self.set(.off)
            }
        }
    }

    // MARK: - Connecting (on q)

    private func begin() {
        guard enabled, let c = central else { return }
        switch c.state {
        case .poweredOn: break
        case .unauthorized: set(.denied); return
        case .poweredOff: set(.radioOff); return
        default: return
        }
        if let p = peripheral {  // reconnects whenever the board comes back in range (no timeout)
            set(.connecting)
            c.connect(p)
            return
        }
        if let s = UserDefaults.standard.string(forKey: Self.savedKey), let id = UUID(uuidString: s),
           let p = c.retrievePeripherals(withIdentifiers: [id]).first {
            use(p)
            return
        }
        set(.searching)
        c.scanForPeripherals(withServices: [Self.service])
    }

    private func use(_ p: CBPeripheral) {
        central?.stopScan()
        peripheral = p
        p.delegate = self
        set(.connecting)
        central?.connect(p)
    }

    private func tryAgainIfDue() {
        if case .failed = status, Date() > retryAt { begin() }
    }

    private func fail(_ why: String) {
        retryAt = Date().addingTimeInterval(30)  // don't keep popping up the pairing dialog
        set(.failed(why))
        if let p = peripheral { central?.cancelPeripheralConnection(p) }
    }

    func centralManagerDidUpdateState(_ c: CBCentralManager) {
        if c.state == .poweredOn { begin() } else if enabled {
            set(c.state == .unauthorized ? .denied : c.state == .poweredOff ? .radioOff : .searching)
        }
    }

    func centralManager(_ c: CBCentralManager, didDiscover p: CBPeripheral, advertisementData: [String: Any],
                        rssi: NSNumber) {
        guard peripheral == nil else { return }
        use(p)
    }

    func centralManager(_ c: CBCentralManager, didConnect p: CBPeripheral) {
        p.discoverServices([Self.service])
    }

    func centralManager(_ c: CBCentralManager, didFailToConnect p: CBPeripheral, error: Error?) {
        if enabled { c.connect(p) }
    }

    func centralManager(_ c: CBCentralManager, didDisconnectPeripheral p: CBPeripheral, error: Error?) {
        rx = nil
        tx = nil
        lock.lock()
        inbox.removeAll()
        lock.unlock()
        guard enabled, p == peripheral else { return }
        if case .failed = status { return }  // tryAgainIfDue reconnects later
        set(.connecting)
        c.connect(p)
    }

    func peripheral(_ p: CBPeripheral, didDiscoverServices error: Error?) {
        guard let s = p.services?.first(where: { $0.uuid == Self.service }) else {
            // Not a Mac Buddy board (or old firmware): forget it and look again
            UserDefaults.standard.removeObject(forKey: Self.savedKey)
            peripheral = nil
            central?.cancelPeripheralConnection(p)
            retryAt = Date().addingTimeInterval(10)
            set(.failed("No Mac Buddy service"))
            return
        }
        p.discoverCharacteristics([Self.rxUUID, Self.txUUID], for: s)
    }

    func peripheral(_ p: CBPeripheral, didDiscoverCharacteristicsFor s: CBService, error: Error?) {
        rx = s.characteristics?.first { $0.uuid == Self.rxUUID }
        tx = s.characteristics?.first { $0.uuid == Self.txUUID }
        guard let tx else { return fail("No Mac Buddy service") }
        // The version is readable only over an encrypted link: this read makes macOS pair (and ask
        // for the code on the board's screen) the first time.
        p.readValue(for: tx)
    }

    func peripheral(_ p: CBPeripheral, didUpdateValueFor c: CBCharacteristic, error: Error?) {
        if let error {
            return fail("Pairing didn't finish (\(error.localizedDescription))")
        }
        if c.isNotifying {
            lock.lock()
            inbox += c.value ?? Data()
            if inbox.count > 65536 { inbox.removeAll() }
            lock.unlock()
        } else {  // the version read: paired and encrypted
            UserDefaults.standard.set(p.identifier.uuidString, forKey: Self.savedKey)
            p.setNotifyValue(true, for: c)
        }
    }

    func peripheral(_ p: CBPeripheral, didUpdateNotificationStateFor c: CBCharacteristic, error: Error?) {
        if let error { return fail(error.localizedDescription) }
        if c.isNotifying {
            dlog("ble mtu \(p.maximumWriteValueLength(for: .withoutResponse))")
            set(.connected)
        }
    }

    func peripheralIsReady(toSendWriteWithoutResponse p: CBPeripheral) { canSend.signal() }

    // MARK: - BoardLink (sender thread)

    func write(_ data: Data, timeout: TimeInterval) throws {
        let deadline = Date().addingTimeInterval(timeout)
        var off = 0
        while off < data.count {
            guard isReady else { throw POSIXError(.ENOTCONN) }
            let sent: Int = q.sync {
                guard let p = peripheral, let rx, p.canSendWriteWithoutResponse else { return 0 }
                let n = min(p.maximumWriteValueLength(for: .withoutResponse), data.count - off)
                p.writeValue(data.subdata(in: off..<off + n), for: rx, type: .withoutResponse)
                return n
            }
            off += sent
            if sent == 0 {
                if Date() > deadline { throw POSIXError(.ETIMEDOUT) }
                _ = canSend.wait(timeout: .now() + 0.05)
            }
        }
    }

    func readAvailable() -> [UInt8] {
        lock.lock()
        defer { lock.unlock() }
        let b = inbox
        inbox.removeAll()
        return b
    }

    func readLine(prefix: String, timeout: TimeInterval) -> String? {
        let deadline = Date().addingTimeInterval(timeout)
        repeat {
            lock.lock()
            while let nl = inbox.firstIndex(of: 10) {
                let s = String(decoding: inbox[..<nl], as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines)
                inbox.removeSubrange(...nl)
                if s.hasPrefix(prefix) {
                    lock.unlock()
                    return s
                }
            }
            lock.unlock()
            usleep(5000)
        } while Date() < deadline
        return nil
    }

    func drainInput() {
        lock.lock()
        inbox.removeAll()
        lock.unlock()
    }

    /// The sender stops using the link; the connection itself stays up for next time.
    func close() { drainInput() }

    /// Forgets the paired board, so the next one found is used (Settings button).
    func forget() {
        q.async {
            UserDefaults.standard.removeObject(forKey: Self.savedKey)
            if let p = self.peripheral { self.central?.cancelPeripheralConnection(p) }
            self.peripheral = nil
            self.rx = nil
            self.tx = nil
            self.retryAt = .distantPast
            if self.enabled { self.begin() }
        }
    }
}
