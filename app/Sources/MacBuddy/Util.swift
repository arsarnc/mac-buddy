import Foundation

/// Debugging: with MAC_BUDDY_DUMP set, appends a timestamped line to <dump>.log.
func dlog(_ s: @autoclosure () -> String) {
    guard let dump = ProcessInfo.processInfo.environment["MAC_BUDDY_DUMP"] else { return }
    let line = String(format: "%.3f ", Date().timeIntervalSince1970.truncatingRemainder(dividingBy: 1000)) + s() + "\n"
    let path = dump + ".log"
    if !FileManager.default.fileExists(atPath: path) { FileManager.default.createFile(atPath: path, contents: nil) }
    if let h = FileHandle(forWritingAtPath: path) {
        h.seekToEndOfFile()
        h.write(Data(line.utf8))
        h.closeFile()
    }
}

// MARK: - Small helpers shared by the collectors

/// Runs a command and returns its standard output ("" if it can't run).
func shell(_ path: String, _ args: [String]) -> String {
    let p = Process()
    p.executableURL = URL(fileURLWithPath: path)
    p.arguments = args
    let pipe = Pipe()
    p.standardOutput = pipe
    p.standardError = FileHandle.nullDevice
    do { try p.run() } catch { return "" }
    let data = pipe.fileHandleForReading.readDataToEndOfFile()
    p.waitUntilExit()
    return String(decoding: data, as: UTF8.self)
}

func sysctlInt(_ name: String) -> Int? {
    var v: Int64 = 0
    var size = MemoryLayout<Int64>.size
    guard sysctlbyname(name, &v, &size, nil, 0) == 0 else { return nil }
    return size == 4 ? Int(Int32(truncatingIfNeeded: v)) : Int(v)
}

func sysctlString(_ name: String) -> String? {
    var size = 0
    guard sysctlbyname(name, nil, &size, nil, 0) == 0, size > 0 else { return nil }
    var buf = [CChar](repeating: 0, count: size)
    guard sysctlbyname(name, &buf, &size, nil, 0) == 0 else { return nil }
    return String(cString: buf)
}

func firstMatch(_ pattern: String, in text: String, group: Int = 1) -> String? {
    guard let re = try? NSRegularExpression(pattern: pattern),
          let m = re.firstMatch(in: text, range: NSRange(text.startIndex..., in: text)),
          let r = Range(m.range(at: group), in: text) else { return nil }
    return String(text[r])
}

/// Shortens s to at most maxBytes of UTF-8 without splitting a character (the board copies into fixed buffers).
func clipUTF8(_ s: String, _ maxBytes: Int) -> String {
    var out = s
    while out.utf8.count > maxBytes { out.removeLast() }
    return out
}

func round1(_ v: Double) -> Double { (v * 10).rounded() / 10 }
func round2(_ v: Double) -> Double { (v * 100).rounded() / 100 }
let GiB = 1_073_741_824.0

// MARK: - Compact JSON for the serial line

/// Writes the small subset of JSON the board needs, with short number formatting
/// (the board reads lines of at most 3 KB).
enum JSON {
    static func encode(_ v: Any) -> String {
        switch v {
        case let b as Bool: return b ? "1" : "0"
        case let i as Int: return String(i)
        case let i as Int64: return String(i)
        case let i as UInt64: return String(i)
        case let d as Double:
            if !d.isFinite { return "0" }
            if d == d.rounded() && abs(d) < 1e15 { return String(Int64(d)) }
            var s = String(format: abs(d) < 10 ? "%.4f" : "%.2f", d)  // small prices keep their digits
            while s.hasSuffix("0") { s.removeLast() }
            if s.hasSuffix(".") { s.removeLast() }
            return s
        case let s as String: return quote(s)
        case let a as [Any]: return "[" + a.map(encode).joined(separator: ",") + "]"
        case let o as [String: Any]:
            return "{" + o.map { quote($0.key) + ":" + encode($0.value) }.joined(separator: ",") + "}"
        default: return "null"
        }
    }

    static func quote(_ s: String) -> String {
        var out = "\""
        for u in s.unicodeScalars {
            switch u {
            case "\"": out += "\\\""
            case "\\": out += "\\\\"
            case "\n", "\r", "\t": out += " "
            default:
                if u.value < 0x20 { continue }
                out.unicodeScalars.append(u)
            }
        }
        return out + "\""
    }
}
