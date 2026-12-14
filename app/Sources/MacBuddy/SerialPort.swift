import Foundation

/// USB serial link to the board (115200 baud, raw).
/// DTR and RTS are kept low so opening the port doesn't reset the ESP32-S3.
final class SerialPort {
    let path: String
    private var fd: Int32 = -1

    // <sys/ttycom.h> ioctls (macros that don't import into Swift)
    private static let TIOCMBIS: UInt = 0x8004_746C
    private static let TIOCMBIC: UInt = 0x8004_746B
    private static let TIOCM_DTR: Int32 = 0x2
    private static let TIOCM_RTS: Int32 = 0x4

    /// USB serial ports that could be the board (ESP32-S3 shows up as /dev/cu.usbmodem*).
    static func candidates() -> [String] {
        let names = (try? FileManager.default.contentsOfDirectory(atPath: "/dev")) ?? []
        return names.filter { $0.hasPrefix("cu.usbmodem") }.sorted().map { "/dev/" + $0 }
    }

    static func findBoard() -> String? { candidates().first }

    func setDTR(_ on: Bool) { setLine(SerialPort.TIOCM_DTR, on) }
    func setRTS(_ on: Bool) { setLine(SerialPort.TIOCM_RTS, on) }

    private func setLine(_ bit: Int32, _ on: Bool) {
        var b = bit
        _ = withUnsafeMutablePointer(to: &b) { ioctl(fd, on ? SerialPort.TIOCMBIS : SerialPort.TIOCMBIC, $0) }
    }

    /// Whatever bytes are waiting right now (never blocks).
    func readAvailable() -> [UInt8] {
        guard fd >= 0 else { return [] }
        var buf = [UInt8](repeating: 0, count: 4096)
        let k = Darwin.read(fd, &buf, buf.count)
        return k > 0 ? Array(buf[0..<k]) : []
    }

    init(path: String) throws {
        self.path = path
        fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK)
        guard fd >= 0 else { throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO) }
        var t = termios()
        tcgetattr(fd, &t)
        cfmakeraw(&t)
        cfsetspeed(&t, speed_t(B115200))
        t.c_cflag |= tcflag_t(CLOCAL | CREAD)
        t.c_cflag &= ~tcflag_t(HUPCL)  // keep the lines as they are when we close
        tcsetattr(fd, TCSANOW, &t)
        var lines = SerialPort.TIOCM_DTR | SerialPort.TIOCM_RTS
        _ = withUnsafeMutablePointer(to: &lines) { ioctl(fd, SerialPort.TIOCMBIC, $0) }
    }

    deinit { close() }

    func close() {
        if fd >= 0 { Darwin.close(fd) }
        fd = -1
    }

    /// Writes everything or throws (gives up after `timeout` seconds of a stalled port).
    func write(_ data: Data, timeout: TimeInterval = 2) throws {
        guard fd >= 0 else { throw POSIXError(.EBADF) }
        let deadline = Date().addingTimeInterval(timeout)
        try data.withUnsafeBytes { (p: UnsafeRawBufferPointer) in
            var off = 0
            while off < p.count {
                let n = Darwin.write(fd, p.baseAddress! + off, p.count - off)
                if n > 0 {
                    off += n
                } else if n < 0 && errno != EAGAIN && errno != EINTR {
                    throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO)
                } else {
                    if Date() > deadline { throw POSIXError(.ETIMEDOUT) }
                    usleep(2000)
                }
            }
        }
    }

    func write(_ s: String) throws { try write(Data(s.utf8)) }

    /// Discards whatever the board has sent (its log output).
    func drainInput() {
        guard fd >= 0 else { return }
        tcflush(fd, TCIFLUSH)
        var buf = [UInt8](repeating: 0, count: 4096)
        while Darwin.read(fd, &buf, buf.count) > 0 {}
    }

    /// Reads up to n bytes, waiting at most `timeout` seconds in total.
    func read(exactly n: Int, timeout: TimeInterval) -> Data {
        var out = Data(capacity: n)
        var buf = [UInt8](repeating: 0, count: min(n, 16384))
        let deadline = Date().addingTimeInterval(timeout)
        while out.count < n && Date() < deadline {
            let k = Darwin.read(fd, &buf, min(buf.count, n - out.count))
            if k > 0 { out.append(contentsOf: buf[0..<k]) } else { usleep(2000) }
        }
        return out
    }

    /// Reads lines until one starts with `prefix` (skipping the board's log output).
    func readLine(prefix: String, timeout: TimeInterval) -> String? {
        var line = [UInt8]()
        var c: UInt8 = 0
        let deadline = Date().addingTimeInterval(timeout)
        while Date() < deadline {
            if Darwin.read(fd, &c, 1) == 1 {
                if c == 10 {
                    let s = String(decoding: line, as: UTF8.self)
                    if s.hasPrefix(prefix) { return s }
                    line.removeAll()
                } else if c != 13 {
                    line.append(c)
                }
            } else {
                usleep(2000)
            }
        }
        return nil
    }
}
