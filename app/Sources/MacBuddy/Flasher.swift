import CryptoKit
import Foundation

/// Installs or erases the board's firmware by talking to the ESP32-S3's built-in ROM bootloader
/// over USB (the same serial protocol esptool uses), so users don't need esptool, Python or PlatformIO.
///
/// The firmware ships inside the app as one merged image (bootloader + partition table + app),
/// written from flash offset 0. See build.sh.
final class Flasher {
    enum Failure: LocalizedError {
        case noBootloader, wrongChip(UInt32), command(String, UInt8), timeout(String), verify, noImage

        var errorDescription: String? {
            switch self {
            case .noBootloader:
                return "The board didn't answer in download mode. Hold BOOT, press and release RST, "
                    + "release BOOT, then try again."
            case .wrongChip(let m): return String(format: "This isn't an ESP32-S3 (chip magic 0x%08X).", m)
            case .command(let c, let e): return String(format: "The board refused %@ (error 0x%02X).", c, e)
            case .timeout(let c): return "The board stopped answering during \(c)."
            case .verify: return "The firmware was written but didn't read back correctly. Try again."
            case .noImage: return "This copy of Mac Buddy doesn't include the firmware (build it with app/build.sh)."
            }
        }
    }

    /// Firmware bundled with the app, and its version ("2.11.0").
    static var bundledImage: URL? { Bundle.main.url(forResource: "firmware", withExtension: "bin") }
    static var bundledVersion: String? {
        Bundle.main.url(forResource: "firmware-version", withExtension: "txt")
            .flatMap { try? String(contentsOf: $0, encoding: .utf8) }?
            .trimmingCharacters(in: .whitespacesAndNewlines)
    }

    static let flashSize = 16 * 1024 * 1024  // JC3248W535
    private static let block = 0x400         // ROM loader's write block size
    private let port: SerialPort
    private let progress: (Double, String) -> Void
    private var rx: [UInt8] = []

    init(port: SerialPort, progress: @escaping (Double, String) -> Void) {
        self.port = port
        self.progress = progress
    }

    // MARK: - Jobs

    func install(_ image: Data) throws {
        try connect()
        progress(0.02, "Erasing…")
        let blocks = (image.count + Self.block - 1) / Self.block
        _ = try command(0x02, "FLASH_BEGIN", words(UInt32(image.count), UInt32(blocks), UInt32(Self.block), 0, 0),
                        timeout: eraseTimeout(image.count))
        for seq in 0..<blocks {
            var chunk = [UInt8](image[(seq * Self.block)..<min(image.count, (seq + 1) * Self.block)])
            chunk += [UInt8](repeating: 0xFF, count: Self.block - chunk.count)
            let sum = chunk.reduce(UInt8(0xEF)) { $0 ^ $1 }
            _ = try command(0x03, "FLASH_DATA", words(UInt32(Self.block), UInt32(seq), 0, 0) + chunk,
                            checksum: UInt32(sum), timeout: 5)
            if seq % 16 == 0 || seq == blocks - 1 {
                progress(0.05 + 0.85 * Double(seq + 1) / Double(blocks),
                         "Writing… \(Int(100 * Double(seq + 1) / Double(blocks)))%")
            }
        }
        progress(0.92, "Checking…")
        let r = try command(0x13, "SPI_FLASH_MD5", words(0, UInt32(image.count), 0, 0),
                            timeout: 10 + Double(image.count) / 100_000)
        let want = Insecure.MD5.hash(data: image).map { String(format: "%02x", $0) }.joined()
        let got = String(decoding: r.data.prefix(32), as: UTF8.self).lowercased()
        guard got == want else { throw Failure.verify }
        progress(0.97, "Restarting the board…")
        restart()
        progress(1, "Done")
    }

    func erase() throws {
        try connect()
        let mb = 1024 * 1024, chunks = Self.flashSize / mb
        for i in 0..<chunks {  // 1 MB at a time so there's progress to show
            progress(Double(i) / Double(chunks), "Erasing… \(i * 100 / chunks)%")
            _ = try command(0x02, "FLASH_BEGIN", words(UInt32(mb), UInt32(mb / Self.block), UInt32(Self.block),
                                                       UInt32(i * mb), 0), timeout: eraseTimeout(mb))
        }
        progress(0.99, "Restarting the board…")
        restart()
        progress(1, "Done")
    }

    // MARK: - Download mode

    /// Resets the chip into its ROM bootloader (USB Serial/JTAG reset, as esptool does it) and syncs.
    private func connect() throws {
        progress(0, "Switching the board to download mode…")
        for attempt in 0..<3 {
            port.setRTS(false); port.setDTR(false)
            usleep(100_000)
            port.setDTR(true); port.setRTS(false)  // GPIO0 low
            usleep(100_000)
            port.setRTS(true); port.setDTR(false)  // reset
            port.setRTS(true)
            usleep(100_000)
            port.setDTR(false); port.setRTS(false)  // run: the ROM sees GPIO0 low and waits for us
            usleep(attempt == 0 ? 300_000 : 800_000)
            port.drainInput()
            rx.removeAll()
            if sync() { break }
            if attempt == 2 { throw Failure.noBootloader }
        }
        let magic = try command(0x0A, "READ_REG", words(0x4000_1000)).value
        guard magic == 9 else { throw Failure.wrongChip(magic) }
        _ = try command(0x0D, "SPI_ATTACH", [UInt8](repeating: 0, count: 8))
        _ = try command(0x0B, "SPI_SET_PARAMS",
                        words(0, UInt32(Self.flashSize), 64 * 1024, 4 * 1024, 256, 0xFFFF))
    }

    private func sync() -> Bool {
        let payload: [UInt8] = [0x07, 0x07, 0x12, 0x20] + [UInt8](repeating: 0x55, count: 32)
        for _ in 0..<8 {
            if (try? command(0x08, "SYNC", payload, timeout: 0.15)) != nil {
                usleep(100_000)  // the ROM answers SYNC several times: drop the extra replies
                port.drainInput()
                rx.removeAll()
                return true
            }
        }
        return false
    }

    /// Back to normal: clear the "force download boot" flag, then pulse reset (RTS).
    private func restart() {
        _ = try? command(0x09, "WRITE_REG", words(0x6000_812C, 0, 1, 0))
        port.setDTR(false)
        port.setRTS(true)
        usleep(200_000)
        port.setRTS(false)
        usleep(200_000)
    }

    private func eraseTimeout(_ bytes: Int) -> TimeInterval { max(10, 30 * Double(bytes) / 1_048_576) }

    // MARK: - Protocol (SLIP-framed request/response)

    private func words(_ w: UInt32...) -> [UInt8] {
        w.flatMap { v in (0..<4).map { UInt8(truncatingIfNeeded: v >> (8 * $0)) } }
    }

    @discardableResult
    private func command(_ op: UInt8, _ name: String, _ data: [UInt8], checksum: UInt32 = 0,
                         timeout: TimeInterval = 3) throws -> (value: UInt32, data: [UInt8]) {
        var pkt: [UInt8] = [0x00, op, UInt8(data.count & 0xFF), UInt8(data.count >> 8)]
        pkt += words(checksum) + data
        var framed: [UInt8] = [0xC0]
        for b in pkt {
            switch b {
            case 0xC0: framed += [0xDB, 0xDC]
            case 0xDB: framed += [0xDB, 0xDD]
            default: framed.append(b)
            }
        }
        framed.append(0xC0)
        try port.write(Data(framed), timeout: max(2, timeout))

        let deadline = Date().addingTimeInterval(timeout)
        while Date() < deadline {
            guard let f = readFrame(until: deadline) else { break }
            guard f.count >= 8, f[0] == 0x01, f[1] == op else { continue }  // stale reply
            let size = Int(f[2]) | Int(f[3]) << 8
            let value = UInt32(f[4]) | UInt32(f[5]) << 8 | UInt32(f[6]) << 16 | UInt32(f[7]) << 24
            let body = Array(f.dropFirst(8).prefix(size))
            if body.count >= 2 {  // the ROM ends each reply with 4 status bytes: [failed, error, 0, 0]
                let st = body.count >= 4 ? body.count - 4 : body.count - 2
                if body[st] != 0 { throw Failure.command(name, body[st + 1]) }
            }
            return (value, body)
        }
        throw Failure.timeout(name)
    }

    private func readFrame(until deadline: Date) -> [UInt8]? {
        while Date() < deadline {
            if let start = rx.firstIndex(of: 0xC0) {
                if let end = rx[(start + 1)...].firstIndex(of: 0xC0) {
                    let raw = Array(rx[(start + 1)..<end])
                    rx.removeSubrange(0..<end)  // keep the closing C0: it may open the next frame
                    if raw.isEmpty { continue }
                    var out: [UInt8] = []
                    var esc = false
                    for b in raw {
                        if esc { out.append(b == 0xDC ? 0xC0 : b == 0xDD ? 0xDB : b); esc = false }
                        else if b == 0xDB { esc = true }
                        else { out.append(b) }
                    }
                    return out
                }
            } else {
                rx.removeAll()
            }
            let more = port.readAvailable()
            if more.isEmpty { usleep(1000) } else { rx += more }
        }
        return nil
    }
}
