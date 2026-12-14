import Foundation

/// Static "About This Mac" details for the board's About page. Serial numbers are not read.
/// Slow (system_profiler takes a few seconds), so it is refreshed every few minutes in the background.
func macInfo() -> [String: Any] {
    var info: [String: Any] = [:]
    let ioreg = shell("/usr/sbin/ioreg", ["-rd1", "-k", "product-name"])
    if let name = firstMatch(#""product-name" = <"([^"]+)">"#, in: ioreg) {
        info["mdl"] = String(name.prefix(48))  // e.g. "MacBook Air (15-inch, M4, 2025)"
    }
    let sp = shell("/usr/sbin/system_profiler", ["SPHardwareDataType", "SPDisplaysDataType", "SPPowerDataType", "-json"])
    if let root = try? JSONSerialization.jsonObject(with: Data(sp.utf8)) as? [String: Any] {
        let hw = (root["SPHardwareDataType"] as? [[String: Any]])?.first ?? [:]
        if info["mdl"] == nil { info["mdl"] = hw["machine_name"] as? String ?? "Mac" }
        info["id"] = hw["machine_model"] as? String ?? ""
        info["chip"] = (hw["chip_type"] as? String) ?? (hw["cpu_type"] as? String) ?? ""
        // "proc 10:0:4:6" = total : ? : performance : efficiency
        let procs = (hw["number_processors"] as? String) ?? ""
        let nums = procs.split(whereSeparator: { !$0.isNumber }).compactMap { Int($0) }
        if let total = nums.first {
            info["cpuN"] = total
            if nums.count >= 4 {
                info["cpuP"] = nums[nums.count - 2]
                info["cpuE"] = nums[nums.count - 1]
            }
        }
        info["mem"] = hw["physical_memory"] as? String ?? ""
        for gpu in root["SPDisplaysDataType"] as? [[String: Any]] ?? [] {
            info["gpuN"] = Int(gpu["sppci_cores"] as? String ?? "") ?? 0
            if let metal = gpu["spdisplays_mtlgpufamilysupport"] as? String {
                info["metal"] = metal.replacingOccurrences(of: "spdisplays_metal", with: "Metal ")
            }
            for d in gpu["spdisplays_ndrvs"] as? [[String: Any]] ?? [] {
                if let res = d["_spdisplays_resolution"] as? String, info["disp"] == nil {
                    info["disp"] = String(res.replacingOccurrences(of: ".00Hz", with: " Hz").prefix(28))
                }
            }
        }
        for p in root["SPPowerDataType"] as? [[String: Any]] ?? [] {
            if let h = p["sppower_battery_health_info"] as? [String: Any] {
                info["bCyc"] = h["sppower_battery_cycle_count"] as? Int ?? 0
                info["bMax"] = h["sppower_battery_health_maximum_capacity"] as? String ?? ""
                info["bHl"] = h["sppower_battery_health"] as? String ?? ""
            }
        }
    }
    if let v = sysctlString("kern.osproductversion") {
        let build = sysctlString("kern.osversion").map { " (\($0))" } ?? ""
        info["os"] = "macOS \(v)\(build)"
    }
    var boot = timeval()
    var size = MemoryLayout<timeval>.size
    if sysctlbyname("kern.boottime", &boot, &size, nil, 0) == 0 { info["boot"] = Int(boot.tv_sec) }
    return info
}
