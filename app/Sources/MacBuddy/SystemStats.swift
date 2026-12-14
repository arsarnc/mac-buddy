import Foundation
import IOKit
import IOKit.ps
import SystemConfiguration

// Live Mac stats. Everything here works without admin rights.

// MARK: - CPU

final class CPUSampler {
    struct Sample {
        var total = 0.0, user = 0.0, system = 0.0
        var cores: [Int] = []
    }

    private var prev: [[UInt32]] = []  // per core: user, system, idle, nice ticks
    let performanceCores = sysctlInt("hw.perflevel0.logicalcpu") ?? 0

    func sample() -> Sample {
        var count: natural_t = 0
        var info: processor_info_array_t?
        var infoCount: mach_msg_type_number_t = 0
        guard host_processor_info(mach_host_self(), PROCESSOR_CPU_LOAD_INFO, &count, &info, &infoCount) == KERN_SUCCESS,
              let info else { return Sample() }
        defer {
            vm_deallocate(mach_task_self_, vm_address_t(UInt(bitPattern: info)),
                          vm_size_t(Int(infoCount) * MemoryLayout<integer_t>.stride))
        }
        var now: [[UInt32]] = []
        for i in 0..<Int(count) {
            let b = Int(CPU_STATE_MAX) * i
            now.append([CPU_STATE_USER, CPU_STATE_SYSTEM, CPU_STATE_IDLE, CPU_STATE_NICE].map {
                UInt32(bitPattern: info[b + Int($0)])
            })
        }
        defer { prev = now }
        guard prev.count == now.count else { return Sample(cores: Array(repeating: 0, count: now.count)) }

        var s = Sample()
        var sum = [0.0, 0.0, 0.0, 0.0]
        for (a, b) in zip(prev, now) {
            let d = (0..<4).map { Double(b[$0] &- a[$0]) }
            let tot = d.reduce(0, +)
            s.cores.append(tot > 0 ? Int(((tot - d[2]) / tot * 100).rounded()) : 0)
            for k in 0..<4 { sum[k] += d[k] }
        }
        let all = sum.reduce(0, +)
        if all > 0 {
            s.total = (all - sum[2]) / all * 100
            s.user = (sum[0] + sum[3]) / all * 100
            s.system = sum[1] / all * 100
        }
        return s
    }
}

func loadAverage() -> [Double] {
    var la = [0.0, 0.0, 0.0]
    getloadavg(&la, 3)
    return la.map(round2)
}

// MARK: - Memory

struct MemoryStats {
    var total = 0.0, used = 0.0           // bytes (used = total - available, like psutil)
    var pressure = -1, level = 0          // pressure %; level 0 normal, 1 warning, 2 critical
    var app = 0.0, wired = 0.0, compressed = 0.0, cached = 0.0  // GB, like Activity Monitor
    var swapUsed = 0.0, swapTotal = 0.0   // GB

    static func read() -> MemoryStats {
        var m = MemoryStats()
        m.total = Double(ProcessInfo.processInfo.physicalMemory)
        var s = vm_statistics64()
        var count = mach_msg_type_number_t(MemoryLayout<vm_statistics64>.size / MemoryLayout<integer_t>.size)
        let ok = withUnsafeMutablePointer(to: &s) {
            $0.withMemoryRebound(to: integer_t.self, capacity: Int(count)) {
                host_statistics64(mach_host_self(), HOST_VM_INFO64, $0, &count)
            }
        } == KERN_SUCCESS
        if ok {
            let page = Double(sysctlInt("hw.pagesize") ?? 16384)
            let free = Double(s.free_count) - Double(s.speculative_count)
            let available = (Double(s.inactive_count) + free) * page
            m.used = m.total - available
            let gb = { (pages: Double) in round1(pages * page / GiB) }
            m.app = gb(max(Double(s.internal_page_count) - Double(s.purgeable_count), 0))
            m.wired = gb(Double(s.wire_count))
            m.compressed = gb(Double(s.compressor_page_count))
            m.cached = gb(Double(s.external_page_count))
        }
        if let lvl = sysctlInt("kern.memorystatus_vm_pressure_level") {
            m.level = [1: 0, 2: 1, 4: 2][lvl] ?? 0
        }
        if let free = sysctlInt("kern.memorystatus_level") { m.pressure = 100 - free }
        var sw = xsw_usage()
        var size = MemoryLayout<xsw_usage>.size
        if sysctlbyname("vm.swapusage", &sw, &size, nil, 0) == 0 {
            m.swapUsed = round1(Double(sw.xsu_used) / GiB)
            m.swapTotal = round1(Double(sw.xsu_total) / GiB)
        }
        return m
    }
}

// MARK: - Disk and battery

func diskUsage() -> (used: Double, total: Double) {
    var st = statfs()
    guard statfs("/System/Volumes/Data", &st) == 0 else { return (0, 0) }
    let total = Double(st.f_blocks) * Double(st.f_bsize)
    let free = Double(st.f_bavail) * Double(st.f_bsize)
    return (round1((total - free) / 1e9), round1(total / 1e9))  // APFS: space used by other volumes counts too
}

struct Battery {
    var percent = -1
    var onAC = false
    var charging: Bool { onAC && percent < 100 }

    static func read() -> Battery {
        var b = Battery()
        guard let info = IOPSCopyPowerSourcesInfo()?.takeRetainedValue(),
              let list = IOPSCopyPowerSourcesList(info)?.takeRetainedValue() as? [CFTypeRef] else { return b }
        for src in list {
            guard let d = IOPSGetPowerSourceDescription(info, src)?.takeUnretainedValue() as? [String: Any],
                  d[kIOPSTypeKey] as? String == kIOPSInternalBatteryType else { continue }
            let cur = d[kIOPSCurrentCapacityKey] as? Double ?? 0
            let max = d[kIOPSMaxCapacityKey] as? Double ?? 100
            b.percent = max > 0 ? Int((cur / max * 100).rounded()) : -1
            b.onAC = d[kIOPSPowerSourceStateKey] as? String == kIOPSACPowerValue
        }
        return b
    }
}

// MARK: - Network

/// Bytes received / sent since boot, all interfaces except loopback (64-bit counters).
func networkBytes() -> (rx: UInt64, tx: UInt64) {
    var mib: [Int32] = [CTL_NET, PF_ROUTE, 0, 0, NET_RT_IFLIST2, 0]
    var len = 0
    guard sysctl(&mib, 6, nil, &len, nil, 0) == 0, len > 0 else { return (0, 0) }
    var buf = [UInt8](repeating: 0, count: len)
    guard sysctl(&mib, 6, &buf, &len, nil, 0) == 0 else { return (0, 0) }
    var rx: UInt64 = 0, tx: UInt64 = 0
    buf.withUnsafeBytes { p in
        var off = 0
        while off + MemoryLayout<if_msghdr>.size <= len {
            let hdr = p.loadUnaligned(fromByteOffset: off, as: if_msghdr.self)
            if Int32(hdr.ifm_type) == RTM_IFINFO2 && off + MemoryLayout<if_msghdr2>.size <= len {
                let m = p.loadUnaligned(fromByteOffset: off, as: if_msghdr2.self)
                if m.ifm_flags & IFF_LOOPBACK == 0 {
                    rx += m.ifm_data.ifi_ibytes
                    tx += m.ifm_data.ifi_obytes
                }
            }
            guard hdr.ifm_msglen > 0 else { break }
            off += Int(hdr.ifm_msglen)
        }
    }
    return (rx, tx)
}

/// Default interface, its kind (Wi-Fi / Ethernet ...) and IPv4 address.
func networkInfo() -> (name: String, kind: String, ip: String) {
    guard let store = SCDynamicStoreCreate(nil, "MacBuddy" as CFString, nil, nil),
          let g = SCDynamicStoreCopyValue(store, "State:/Network/Global/IPv4" as CFString) as? [String: Any],
          let dev = g["PrimaryInterface"] as? String else { return ("", "", "") }
    var kind = "VPN / other"
    if let all = SCNetworkInterfaceCopyAll() as? [SCNetworkInterface] {
        for i in all where SCNetworkInterfaceGetBSDName(i) as String? == dev {
            if let n = SCNetworkInterfaceGetLocalizedDisplayName(i) as String? { kind = n }
        }
    }
    var ip = ""
    var addrs: UnsafeMutablePointer<ifaddrs>?
    if getifaddrs(&addrs) == 0 {
        var p = addrs
        while let a = p {
            if String(cString: a.pointee.ifa_name) == dev, let sa = a.pointee.ifa_addr,
               sa.pointee.sa_family == UInt8(AF_INET) {
                var host = [CChar](repeating: 0, count: Int(NI_MAXHOST))
                getnameinfo(sa, socklen_t(sa.pointee.sa_len), &host, socklen_t(host.count), nil, 0, NI_NUMERICHOST)
                ip = String(cString: host)
            }
            p = a.pointee.ifa_next
        }
        freeifaddrs(addrs)
    }
    return (dev, String(kind.prefix(16)), ip)
}

// MARK: - GPU (IOAccelerator performance statistics)

struct GPUStats {
    var busy = -1, renderer = -1, tiler = -1
    var memInUse = 0.0, memAlloc = 0.0  // GB

    static func read() -> GPUStats {
        var g = GPUStats()
        var iter: io_iterator_t = 0
        guard IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOAccelerator"), &iter) == KERN_SUCCESS
        else { return g }
        defer { IOObjectRelease(iter) }
        while case let entry = IOIteratorNext(iter), entry != 0 {
            defer { IOObjectRelease(entry) }
            guard let stats = IORegistryEntryCreateCFProperty(entry, "PerformanceStatistics" as CFString,
                                                              kCFAllocatorDefault, 0)?
                .takeRetainedValue() as? [String: Any] else { continue }
            let int = { (k: String) in (stats[k] as? NSNumber)?.intValue }
            g.busy = int("Device Utilization %") ?? -1
            g.renderer = int("Renderer Utilization %") ?? -1
            g.tiler = int("Tiler Utilization %") ?? -1
            g.memInUse = round1(Double(int("In use system memory") ?? 0) / GiB)
            g.memAlloc = round1(Double(int("Alloc system memory") ?? 0) / GiB)
            if g.busy >= 0 { break }
        }
        return g
    }
}

// MARK: - CPU temperature (Apple Silicon HID sensors; private API loaded at run time)

final class TempReader {
    private typealias CreateFn = @convention(c) (CFAllocator?) -> UnsafeMutableRawPointer?
    private typealias SetMatchingFn = @convention(c) (UnsafeMutableRawPointer, CFDictionary) -> Void
    private typealias CopyServicesFn = @convention(c) (UnsafeMutableRawPointer) -> UnsafeMutableRawPointer?
    private typealias CopyPropertyFn = @convention(c) (UnsafeMutableRawPointer, CFString) -> UnsafeMutableRawPointer?
    private typealias CopyEventFn = @convention(c) (UnsafeMutableRawPointer, Int64, Int32, Int64) -> UnsafeMutableRawPointer?
    private typealias GetFloatFn = @convention(c) (UnsafeMutableRawPointer, Int32) -> Double

    private var client: UnsafeMutableRawPointer?
    private var copyServices: CopyServicesFn?
    private var copyProperty: CopyPropertyFn?
    private var copyEvent: CopyEventFn?
    private var getFloat: GetFloatFn?

    init() {
        guard let lib = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW) else { return }
        func sym<T>(_ name: String, _: T.Type) -> T? {
            dlsym(lib, name).map { unsafeBitCast($0, to: T.self) }
        }
        guard let create = sym("IOHIDEventSystemClientCreate", CreateFn.self),
              let setMatching = sym("IOHIDEventSystemClientSetMatching", SetMatchingFn.self) else { return }
        copyServices = sym("IOHIDEventSystemClientCopyServices", CopyServicesFn.self)
        copyProperty = sym("IOHIDServiceClientCopyProperty", CopyPropertyFn.self)
        copyEvent = sym("IOHIDServiceClientCopyEvent", CopyEventFn.self)
        getFloat = sym("IOHIDEventGetFloatValue", GetFloatFn.self)
        client = create(kCFAllocatorDefault)
        // Apple vendor usage page 0xFF00, usage 5 = temperature sensors
        let match = ["PrimaryUsagePage": 0xFF00, "PrimaryUsage": 5] as CFDictionary
        if let client { setMatching(client, match) }
    }

    /// Hottest SoC die sensor ("PMU tdie*"), in C, or nil.
    func cpuTemp() -> Double? {
        guard let client, let copyServices, let copyProperty, let copyEvent, let getFloat,
              let raw = copyServices(client) else { return nil }
        let services = Unmanaged<CFArray>.fromOpaque(raw).takeRetainedValue()
        var hottest: Double?
        for i in 0..<CFArrayGetCount(services) {
            guard let svcPtr = CFArrayGetValueAtIndex(services, i) else { continue }
            let svc = UnsafeMutableRawPointer(mutating: svcPtr)
            guard let nameRaw = copyProperty(svc, "Product" as CFString) else { continue }
            let name = Unmanaged<AnyObject>.fromOpaque(nameRaw).takeRetainedValue() as? String ?? ""
            guard name.contains("tdie"), let ev = copyEvent(svc, 15, 0, 0) else { continue }  // 15 = temperature
            let t = getFloat(ev, 15 << 16)
            Unmanaged<AnyObject>.fromOpaque(ev).release()
            if t > 0 && t < 130 { hottest = max(hottest ?? t, t) }
        }
        return hottest
    }
}

// MARK: - Top apps (ps, grouped by app name like "Safari (12)")

func topProcesses(_ n: Int = 5) -> (cpu: [[Any]], mem: [[Any]]) {
    let out = shell("/bin/ps", ["-Aceo", "pcpu=,rss=,comm="])
    var groups: [String: (cpu: Double, rss: Double, count: Int)] = [:]
    for line in out.split(separator: "\n") {
        let parts = line.split(separator: " ", maxSplits: 2, omittingEmptySubsequences: true)
        guard parts.count == 3, let cpu = Double(parts[0]), let rss = Double(parts[1]) else { continue }
        let name = parts[2].trimmingCharacters(in: .whitespaces)
        var g = groups[name] ?? (0, 0, 0)
        g.cpu += cpu
        g.rss += rss
        g.count += 1
        groups[name] = g
    }
    func label(_ name: String, _ count: Int) -> String {
        let short = String(name.prefix(20))
        return count > 1 ? "\(short) (\(count))" : short
    }
    let byCpu = groups.sorted { $0.value.cpu > $1.value.cpu }.prefix(n)
    let byMem = groups.sorted { $0.value.rss > $1.value.rss }.prefix(n)
    return (byCpu.map { [label($0.key, $0.value.count), Int($0.value.cpu.rounded())] },
            byMem.map { [label($0.key, $0.value.count), round2($0.value.rss / 1_048_576)] })
}

// MARK: - Names

func computerName() -> String {
    let name = SCDynamicStoreCopyComputerName(nil, nil) as String? ?? ""
    return String((name.isEmpty ? (Host.current().localizedName ?? "Mac") : name).prefix(30))
}
