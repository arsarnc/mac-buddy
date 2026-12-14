import Foundation
import CoreGraphics
import ImageIO
import UniformTypeIdentifiers

/// Pulls each page's frame buffer from the board and saves it as PNG.
/// "SHOT p" renders page p and holds it; "ROWS y n" returns n rows of RGB565 with a byte sum
/// (small blocks, retried: the ESP32-S3's USB output can stall); "DONE" resumes normal drawing.
enum Screenshots {
    static let pages = ["1-overview", "2-cpu", "3-gpu", "4-memory", "5-network", "6-claude", "7-about", "8-weather", "9-stocks", "10-stock-detail", "11-now-playing", "12-calendar", "13-clock", "14-weather-detail"]
    static let folder = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Pictures/Mac Buddy")
    private static let blockRows = 16

    static func take(_ port: SerialPort) -> (saved: [URL], error: String?) {
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let stamp: String = {
            let f = DateFormatter()
            f.dateFormat = "yyyyMMdd-HHmmss"
            return f.string(from: Date())
        }()
        var saved: [URL] = []
        defer { try? port.write("DONE\n") }
        for (i, name) in pages.enumerated() {
            var header: String?
            for _ in 0..<3 {  // the board's USB can stall for several seconds; ask again
                port.drainInput()
                try? port.write("SHOT \(i)\n")
                header = port.readLine(prefix: "SHOT ", timeout: 8)
                if header != nil { break }
            }
            guard let parts = header?.split(separator: " "), parts.count == 3,
                  let w = Int(parts[1]), let h = Int(parts[2]) else {
                return (saved, "No answer from the board (old firmware?)")
            }
            var frame = Data(capacity: w * h * 2)
            var y = 0
            while y < h {
                let n = min(blockRows, h - y)
                var ok = false
                for _ in 0..<6 {
                    port.drainInput()
                    try? port.write("ROWS \(y) \(n)\n")
                    guard let line = port.readLine(prefix: "ROWS ", timeout: 3) else { continue }
                    let f = line.split(separator: " ")
                    guard f.count == 4, let want = UInt64(f[3]) else { continue }
                    let data = port.read(exactly: n * w * 2, timeout: 3)
                    if data.count == n * w * 2 && data.reduce(UInt64(0), { $0 + UInt64($1) }) == want {
                        frame.append(data)
                        ok = true
                        break
                    }
                }
                if !ok { return (saved, "Block at row \(y) kept failing") }
                y += n
            }
            let url = folder.appendingPathComponent("\(stamp)-\(name).png")
            if writePNG(url, w, h, frame) { saved.append(url) }
        }
        return (saved, nil)
    }

    private static func writePNG(_ url: URL, _ w: Int, _ h: Int, _ rgb565: Data) -> Bool {
        var rgba = [UInt8](repeating: 255, count: w * h * 4)
        rgb565.withUnsafeBytes { (p: UnsafeRawBufferPointer) in
            for i in 0..<(w * h) {
                let v = UInt16(p[i * 2]) | UInt16(p[i * 2 + 1]) << 8
                let r = UInt8((v >> 11) & 0x1F), g = UInt8((v >> 5) & 0x3F), b = UInt8(v & 0x1F)
                rgba[i * 4] = r << 3 | r >> 2
                rgba[i * 4 + 1] = g << 2 | g >> 4
                rgba[i * 4 + 2] = b << 3 | b >> 2
            }
        }
        guard let provider = CGDataProvider(data: Data(rgba) as CFData),
              let image = CGImage(width: w, height: h, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: w * 4,
                                  space: CGColorSpaceCreateDeviceRGB(),
                                  bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue),
                                  provider: provider, decode: nil, shouldInterpolate: false, intent: .defaultIntent),
              let dest = CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil)
        else { return false }
        CGImageDestinationAddImage(dest, image, nil)
        return CGImageDestinationFinalize(dest)
    }
}
