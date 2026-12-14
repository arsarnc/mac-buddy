import Foundation

/// Claude Code token usage, read from Claude Code's local logs (~/.claude/projects/**/*.jsonl).
/// Only new bytes are read each time (files are followed by offset); the last 24 hours are kept.
/// Counts every Claude Code session on this Mac, including ones driven through Remote Control.
final class ClaudeUsage {
    private struct Event {
        let t: Double
        let model: String
        let input, output, cacheRead, cacheWrite: Int
        let project: String
    }

    private let root = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent(".claude/projects")
    private let keep: Double = 24 * 3600
    private let block: Double = 5 * 3600  // plan usage resets in 5-hour windows
    private var offsets: [String: UInt64] = [:]
    private var events: [Event] = []
    private var seen = Set<String>()       // the same response can be logged more than once
    private var projectOf: [String: String] = [:]
    private let iso: ISO8601DateFormatter = {
        let f = ISO8601DateFormatter()
        f.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        return f
    }()
    private let isoPlain = ISO8601DateFormatter()

    static func shortModel(_ name: String) -> String {
        guard name.hasPrefix("claude-") else { return name.isEmpty ? "?" : name }
        let parts = name.dropFirst(7).split(separator: "-")
        guard let family = parts.first else { return name }
        let version = parts.dropFirst().filter { $0.count <= 2 && $0.allSatisfy(\.isNumber) }.joined(separator: ".")
        return (family.capitalized + " " + version).trimmingCharacters(in: .whitespaces)
    }

    private func readNew() {
        let cutoff = Date().timeIntervalSince1970 - keep
        let keys: [URLResourceKey] = [.contentModificationDateKey, .fileSizeKey, .isRegularFileKey]
        guard let walker = FileManager.default.enumerator(at: root, includingPropertiesForKeys: keys) else { return }
        for case let url as URL in walker where url.pathExtension == "jsonl" {
            guard let v = try? url.resourceValues(forKeys: Set(keys)), v.isRegularFile == true,
                  let mtime = v.contentModificationDate?.timeIntervalSince1970, mtime >= cutoff,
                  let size = v.fileSize.map(UInt64.init) else { continue }
            let path = url.path
            var start = offsets[path] ?? 0
            if size < start { start = 0 }  // file was rewritten
            if size == start { continue }
            guard let fh = try? FileHandle(forReadingFrom: url) else { continue }
            defer { try? fh.close() }
            try? fh.seek(toOffset: start)
            guard let data = try? fh.readToEnd(), let last = data.lastIndex(of: 10) else { continue }
            let end = last - data.startIndex + 1  // leave a half-written last line for next time
            offsets[path] = start + UInt64(end)
            for raw in data.prefix(end).split(separator: 10) {
                guard raw.count > 20, let line = String(data: raw, encoding: .utf8), line.contains("\"usage\""),
                      let d = try? JSONSerialization.jsonObject(with: Data(raw)) as? [String: Any],
                      let msg = d["message"] as? [String: Any], let u = msg["usage"] as? [String: Any],
                      let ts = d["timestamp"] as? String, let model = msg["model"] as? String,
                      !model.hasPrefix("<") else { continue }
                let key = "\(msg["id"] as? String ?? "")|\(d["requestId"] as? String ?? "")"
                guard seen.insert(key).inserted,
                      let date = iso.date(from: ts) ?? isoPlain.date(from: ts) else { continue }
                let t = date.timeIntervalSince1970
                guard t >= cutoff else { continue }
                if projectOf[path] == nil {
                    let cwd = (d["cwd"] as? String ?? "").trimmingCharacters(in: CharacterSet(charactersIn: "/"))
                    projectOf[path] = cwd.isEmpty ? "?" : (cwd as NSString).lastPathComponent
                }
                let n = { (k: String) in u[k] as? Int ?? 0 }
                events.append(Event(t: t, model: model, input: n("input_tokens"), output: n("output_tokens"),
                                    cacheRead: n("cache_read_input_tokens"),
                                    cacheWrite: n("cache_creation_input_tokens"), project: projectOf[path]!))
            }
        }
        events.sort { $0.t < $1.t }
        events.removeAll { $0.t < cutoff }
    }

    /// Compact summary for the board (short keys to fit the serial line).
    func summary(anonymize: Bool) -> [String: Any] {
        readNew()
        let now = Date().timeIntervalSince1970
        let midnight = Calendar.current.startOfDay(for: Date()).timeIntervalSince1970
        let today = events.filter { $0.t >= midnight }
        func totals(_ evs: [Event]) -> [Int] {
            [evs.reduce(0) { $0 + $1.input }, evs.reduce(0) { $0 + $1.output },
             evs.reduce(0) { $0 + $1.cacheRead }, evs.reduce(0) { $0 + $1.cacheWrite }]
        }

        // Current 5-hour window: starts at the hour of the first request after a 5-hour gap
        var blockStart: Double?
        for e in events where blockStart == nil || e.t >= blockStart! + block {
            blockStart = e.t - e.t.truncatingRemainder(dividingBy: 3600)
        }
        let start = blockStart ?? 0
        let active = blockStart != nil && now < start + block
        let inBlock = active ? events.filter { $0.t >= start } : []
        let bt = totals(inBlock)
        let minutes = max((now - start) / 60, 1)

        var perMin = [Int](repeating: 0, count: 60)
        for e in events {
            let age = Int((now - e.t) / 60)
            if (0..<60).contains(age) { perMin[59 - age] += e.output }
        }

        var models: [String: (out: Int, req: Int)] = [:]
        var projects: [String: Int] = [:]
        for e in today {
            let m = ClaudeUsage.shortModel(e.model)
            models[m, default: (0, 0)].out += e.output
            models[m, default: (0, 0)].req += 1
            projects[e.project, default: 0] += e.input + e.output + e.cacheWrite
        }
        let topModels = models.sorted { $0.value.out > $1.value.out }.prefix(3)
        let topProjects = projects.sorted { $0.value > $1.value }.prefix(4)

        return [
            "td": totals(today) + [today.count],  // today: in, out, cache read, cache write, requests
            "bk": [Int(start), Int(start + block)] + bt + [inBlock.count, active ? 1 : 0],
            "br": active ? Int((Double(bt[1]) / minutes).rounded()) : 0,  // output tokens/min in the window
            "pm": perMin,
            "md": topModels.map { [String($0.key.prefix(14)), $0.value.out, $0.value.req] },
            "pj": topProjects.enumerated().map { i, p in
                [anonymize ? "project-\(Character(UnicodeScalar(97 + i)!))" : String(p.key.prefix(18)), p.value]
            },
        ]
    }
}
