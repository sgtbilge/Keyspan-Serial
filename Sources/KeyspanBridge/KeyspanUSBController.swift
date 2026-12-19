import Darwin
import Foundation
import IOKit
import IOKit.usb
@preconcurrency import IOUSBHost
public struct KeyspanLogEntry: Identifiable, Sendable {
    public let id = UUID()
    public let timestamp: Date
    public let message: String

    public init(timestamp: Date = Date(), message: String) {
        self.timestamp = timestamp
        self.message = message
    }
}

public struct KeyspanLoopbackResult: Sendable {
    public let portIndex: Int
    public let passed: Bool
    public let bytesSent: Int
    public let bytesReceived: Int
    public let detail: String
}

private final class UncheckedBox<T>: @unchecked Sendable {
    var value: T
    init(_ value: T) { self.value = value }
}

private final class PortRuntime: @unchecked Sendable {
    let index: Int
    var profile: KeyspanDeviceProfile
    var config: KeyspanPortConfig

    var inPipes: [IOUSBHostPipe?] = [nil, nil]
    var outPipes: [IOUSBHostPipe?] = [nil, nil]
    var inAckPipe: IOUSBHostPipe?
    var outCtrlPipe: IOUSBHostPipe?

    var inBuffers: [NSMutableData] = []
    var inAckBuffer: NSMutableData?

    var outFlip: Int = 0
    var active: Bool = false
    var includeClockingNext: Bool = true

    var masterFD: Int32 = -1
    var slaveFD: Int32 = -1
    var slavePath: String = ""
    let symlinkPath: String
    var readSource: DispatchSourceRead?

    // Loopback test capture
    var loopbackCaptureActive: Bool = false
    var loopbackCapturedData = Data()
    var loopbackSemaphore: DispatchSemaphore?

    // Last observed termios signature from slaveFD
    var lastTermiosBaud: speed_t = 9600
    var lastTermiosCflag: tcflag_t = 0
    var lastTermiosIflag: tcflag_t = 0

    var snapshot: KeyspanPortSnapshot

    init(index: Int, profile: KeyspanDeviceProfile) {
        self.index = index
        self.profile = profile
        self.symlinkPath = "/tmp/cu.KeyspanUSA28-\(index + 1)"
        self.config = KeyspanPortConfig()
        keyspan_port_config_init_default(&self.config)
        self.config.dtr = true
        self.config.rts = true
        self.snapshot = KeyspanPortSnapshot(id: index)
        self.snapshot.dtr = true
        self.snapshot.rts = true
        self.snapshot.symlinkPath = self.symlinkPath
    }
}

public final class KeyspanUSBController: @unchecked Sendable {
    private let queue = DispatchQueue(label: "com.triangulum-research.keyspan.usb", qos: .userInitiated)
    private let ioQueue = DispatchQueue(label: "com.triangulum-research.keyspan.io", qos: .userInitiated)

    private var notifyPort: IONotificationPortRef?
    private var matchIterator: io_iterator_t = 0
    private var termIterator: io_iterator_t = 0
    private var termTimer: DispatchSourceTimer?

    private var activeLocationID: UInt32 = 0
    private var hostDevice: IOUSBHostDevice?
    private var hostInterface: IOUSBHostInterface?
    private var instatPipe: IOUSBHostPipe?
    private var instatBuffer: NSMutableData?
    private var activeProfile: KeyspanDeviceProfile?
    private var ports: [PortRuntime] = []

    private var isRunning = false
    private var currentSnapshot = KeyspanDeviceSnapshot()

    public var onSnapshot: (@Sendable (KeyspanDeviceSnapshot) -> Void)?
    public var onLog: (@Sendable (KeyspanLogEntry) -> Void)?

    public init() {}

    deinit {
        stop()
    }

    public func currentDeviceSnapshot() -> KeyspanDeviceSnapshot {
        queue.sync { currentSnapshot }
    }

    // MARK: - Lifecycle

    public func start() {
        queue.async {
            guard !self.isRunning else { return }
            self.isRunning = true
            self.log("Starting Keyspan USB + PTY bridge (VID 0x06CD)…")
            self.setupHotplugNotifications()
            self.scanExistingDevices()
        }
    }

    public func stop() {
        queue.sync {
            guard self.isRunning else { return }
            self.isRunning = false
            self.teardownHotplugNotifications()
            self.teardownActiveConnection(reason: "Bridge stopped")
        }
    }

    // MARK: - One-shot CLI Helpers

    public struct DiscoveredUSBDevice: Sendable {
        public let vendorID: UInt16
        public let productID: UInt16
        public let bcdDevice: UInt16
        public let locationID: UInt32
        public let isPreEnumeration: Bool
        public let isActive: Bool
        public let description: String
    }

    public static func probeConnectedDevices() -> [DiscoveredUSBDevice] {
        var result: [DiscoveredUSBDevice] = []
        guard let matching = IOServiceMatching("IOUSBHostDevice") else {
            return result
        }

        var iter: io_iterator_t = 0
        guard IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iter) == KERN_SUCCESS else {
            return result
        }
        defer { IOObjectRelease(iter) }

        while case let svc = IOIteratorNext(iter), svc != 0 {
            defer { IOObjectRelease(svc) }
            let vid = readIntProp(svc, kUSBVendorID) ?? 0
            guard vid == Int(KEYSPAN_VENDOR_ID) else { continue }
            let pid = readIntProp(svc, kUSBProductID) ?? 0
            let bcd = readIntProp(svc, kUSBDeviceReleaseNumber) ?? 0
            let loc = readUInt32Prop(svc, kUSBDevicePropertyLocationID) ?? 0
            let pre = keyspan_is_pre_enumeration_pid(UInt16(pid)) && ((bcd & 0x8000) != 0)
            let act = keyspan_is_active_pid(UInt16(pid))

            let stateStr: String
            if pre {
                stateStr = "Pre-enumeration (EZ-USB awaiting firmware)"
            } else if act {
                let name = keyspan_profile_for_active_pid(UInt16(pid)).map { String(cString: $0.pointee.modelName) } ?? "Active Keyspan"
                stateStr = "Active (\(name))"
            } else {
                stateStr = "Unknown Keyspan PID"
            }

            result.append(DiscoveredUSBDevice(
                vendorID: UInt16(vid),
                productID: UInt16(pid),
                bcdDevice: UInt16(bcd),
                locationID: loc,
                isPreEnumeration: pre,
                isActive: act,
                description: String(format: "VID 0x%04X PID 0x%04X bcd 0x%04X @ 0x%08X — %@", vid, pid, bcd, loc, stateStr)
            ))
        }
        return result
    }

    public func loadFirmwareIfNeededAndWait(timeoutSeconds: TimeInterval = 12.0) -> Result<DiscoveredUSBDevice, Error> {
        let deadline = Date().addingTimeInterval(timeoutSeconds)
        var uploaded = false

        while Date() < deadline {
            let devices = Self.probeConnectedDevices()
            if let active = devices.first(where: { $0.isActive }) {
                return .success(active)
            }
            if let pre = devices.first(where: { $0.isPreEnumeration }), !uploaded {
                if let svc = Self.findDeviceService(locationID: pre.locationID, productID: pre.productID) {
                    defer { IOObjectRelease(svc) }
                    do {
                        try uploadFirmwareSync(service: svc, pid: pre.productID)
                        uploaded = true
                    } catch {
                        return .failure(error)
                    }
                }
            }
            Thread.sleep(forTimeInterval: 0.25)
        }

        return .failure(NSError(
            domain: "KeyspanUSB",
            code: Int(kIOReturnTimeout),
            userInfo: [NSLocalizedDescriptionKey: "Timed out waiting for Keyspan adapter to re-enumerate."]
        ))
    }

    public func connectSyncOnce(timeoutSeconds: TimeInterval = 8.0) -> Error? {
        let sem = DispatchSemaphore(value: 0)
        let outErr = UncheckedBox<Error?>(nil)
        queue.async {
            self.isRunning = true
            let devices = Self.probeConnectedDevices()
            guard let active = devices.first(where: { $0.isActive }) else {
                outErr.value = NSError(
                    domain: "KeyspanUSB",
                    code: Int(kIOReturnNotFound),
                    userInfo: [NSLocalizedDescriptionKey: "No active Keyspan USA-28/28X device found."]
                )
                sem.signal()
                return
            }
            guard let svc = Self.findDeviceService(locationID: active.locationID, productID: active.productID) else {
                outErr.value = NSError(
                    domain: "KeyspanUSB",
                    code: Int(kIOReturnNoDevice),
                    userInfo: [NSLocalizedDescriptionKey: "Could not locate IOService for active Keyspan adapter."]
                )
                sem.signal()
                return
            }
            defer { IOObjectRelease(svc) }
            outErr.value = self.attachActiveDeviceSync(service: svc, pid: active.productID, bcdDevice: active.bcdDevice, locationID: active.locationID)
            sem.signal()
        }
        if sem.wait(timeout: .now() + timeoutSeconds) == .timedOut {
            return NSError(domain: "KeyspanUSB", code: Int(kIOReturnTimeout), userInfo: [NSLocalizedDescriptionKey: "Connection timed out"])
        }
        return outErr.value
    }

    // MARK: - Port Control API

    public func updatePort(
        portIndex: Int,
        baudRate: UInt32? = nil,
        dataBits: UInt8? = nil,
        stopBitsHalf: UInt8? = nil,
        parity: KeyspanParityOption? = nil,
        flowControl: KeyspanFlowControlOption? = nil,
        dtr: Bool? = nil,
        rts: Bool? = nil,
        loopbackMode: Bool? = nil
    ) {
        queue.async {
            guard portIndex >= 0 && portIndex < self.ports.count else { return }
            let port = self.ports[portIndex]
            var clockChanged = false

            if let b = baudRate, b != port.config.baudRate {
                port.config.baudRate = b
                port.snapshot.baudRate = b
                clockChanged = true
            }
            if let d = dataBits {
                port.config.dataBits = d
                port.snapshot.dataBits = d
            }
            if let s = stopBitsHalf {
                port.config.stopBitsHalf = s
                port.snapshot.stopBitsHalf = s
            }
            if let p = parity {
                port.config.parity = KeyspanParity(rawValue: p.rawValue)
                port.snapshot.parity = p
            }
            if let fc = flowControl {
                port.snapshot.flowControl = fc
                port.config.ctsFlowControl = (fc == .ctsRts)
                port.config.xonFlowControl = (fc == .xonXoff)
            }
            if let v = dtr {
                port.config.dtr = v
                port.snapshot.dtr = v
            }
            if let v = rts {
                port.config.rts = v
                port.snapshot.rts = v
            }
            if let lb = loopbackMode {
                port.config.loopbackMode = lb
                port.snapshot.loopbackMode = lb
            }

            self.sendPortControl(port, resetMode: 0, includeClocking: clockChanged)
            self.publishSnapshotLocked()
        }
    }

    public func sendBreak(portIndex: Int, durationMs: Int = 250) {
        queue.async {
            guard portIndex >= 0 && portIndex < self.ports.count else { return }
            let port = self.ports[portIndex]
            port.config.breakOn = true
            port.snapshot.breakOn = true
            self.sendPortControl(port, resetMode: 0, includeClocking: false)
            self.publishSnapshotLocked()

            self.queue.asyncAfter(deadline: .now() + .milliseconds(durationMs)) {
                guard portIndex < self.ports.count else { return }
                port.config.breakOn = false
                port.snapshot.breakOn = false
                self.sendPortControl(port, resetMode: 0, includeClocking: false)
                self.publishSnapshotLocked()
            }
        }
    }

    public func runHardwareLoopbackTest(portIndex: Int, completion: @escaping @Sendable (KeyspanLoopbackResult) -> Void) {
        queue.async {
            guard portIndex >= 0 && portIndex < self.ports.count else {
                completion(KeyspanLoopbackResult(portIndex: portIndex, passed: false, bytesSent: 0, bytesReceived: 0, detail: "Port \(portIndex + 1) not active"))
                return
            }
            let port = self.ports[portIndex]
            guard port.active else {
                completion(KeyspanLoopbackResult(portIndex: portIndex, passed: false, bytesSent: 0, bytesReceived: 0, detail: "Port \(portIndex + 1) is disconnected"))
                return
            }

            let payloadStr = "KEYSPAN-USA28X-LOOPBACK-PORT-\(portIndex + 1)-0123456789ABCDEF\r\n"
            let expected = Data(payloadStr.utf8)

            let savedLoopback = port.config.loopbackMode
            let savedBaud = port.config.baudRate
            let savedFlowCts = port.config.ctsFlowControl
            let savedFlowXon = port.config.xonFlowControl

            port.config.baudRate = 115200
            port.config.dataBits = 8
            port.config.stopBitsHalf = 2
            port.config.parity = KEYSPAN_PARITY_NONE
            port.config.ctsFlowControl = false
            port.config.xonFlowControl = false
            port.config.loopbackMode = true
            self.sendPortControl(port, resetMode: 0, includeClocking: true)

            let sem = DispatchSemaphore(value: 0)
            port.loopbackCapturedData.removeAll(keepingCapacity: true)
            port.loopbackSemaphore = sem
            port.loopbackCaptureActive = true

            // Allow hardware UART to settle into loopback mode
            self.queue.asyncAfter(deadline: .now() + .milliseconds(60)) {
                self.sendPayload(on: port, data: expected)

                DispatchQueue.global(qos: .userInitiated).async {
                    let deadline = Date().addingTimeInterval(2.5)
                    while Date() < deadline {
                        let count = self.queue.sync { port.loopbackCapturedData.count }
                        if count >= expected.count {
                            break
                        }
                        _ = sem.wait(timeout: .now() + 0.15)
                    }

                    let result: KeyspanLoopbackResult = self.queue.sync {
                        port.loopbackCaptureActive = false
                        port.loopbackSemaphore = nil
                        let received = port.loopbackCapturedData

                        port.config.loopbackMode = savedLoopback
                        port.config.baudRate = savedBaud
                        port.config.ctsFlowControl = savedFlowCts
                        port.config.xonFlowControl = savedFlowXon
                        port.snapshot.loopbackMode = savedLoopback
                        self.sendPortControl(port, resetMode: 0, includeClocking: true)
                        self.publishSnapshotLocked()

                        let matched = (received == expected)
                        let detail: String
                        if matched {
                            detail = "Matched \(received.count)/\(expected.count) bytes @ 115200 8N1"
                        } else {
                            detail = "Expected \(expected.count) bytes, received \(received.count) bytes (\(received.hexStringPreview()))"
                        }
                        self.log("Loopback test Port \(portIndex + 1): \(matched ? "PASS" : "FAIL") — \(detail)")
                        return KeyspanLoopbackResult(
                            portIndex: portIndex,
                            passed: matched,
                            bytesSent: expected.count,
                            bytesReceived: received.count,
                            detail: detail
                        )
                    }
                    completion(result)
                }
            }
        }
    }

    // MARK: - Hotplug & Discovery

    private func setupHotplugNotifications() {
        let port = IONotificationPortCreate(kIOMainPortDefault)
        guard let port else { return }
        self.notifyPort = port
        IONotificationPortSetDispatchQueue(port, queue)

        guard let matchDict = IOServiceMatching("IOUSBHostDevice") as NSMutableDictionary? else { return }

        let selfPtr = Unmanaged.passUnretained(self).toOpaque()

        if let copyMatch = matchDict.mutableCopy() as? NSMutableDictionary {
            IOServiceAddMatchingNotification(
                port,
                kIOMatchedNotification,
                copyMatch,
                { refcon, iterator in
                    guard let refcon else { return }
                    let obj = Unmanaged<KeyspanUSBController>.fromOpaque(refcon).takeUnretainedValue()
                    obj.handleMatchedServices(iterator)
                },
                selfPtr,
                &matchIterator
            )
            drainIterator(matchIterator)
        }

        if let copyTerm = matchDict.mutableCopy() as? NSMutableDictionary {
            IOServiceAddMatchingNotification(
                port,
                kIOTerminatedNotification,
                copyTerm,
                { refcon, iterator in
                    guard let refcon else { return }
                    let obj = Unmanaged<KeyspanUSBController>.fromOpaque(refcon).takeUnretainedValue()
                    obj.handleTerminatedServices(iterator)
                },
                selfPtr,
                &termIterator
            )
            drainIterator(termIterator)
        }
    }

    private func teardownHotplugNotifications() {
        if matchIterator != 0 {
            IOObjectRelease(matchIterator)
            matchIterator = 0
        }
        if termIterator != 0 {
            IOObjectRelease(termIterator)
            termIterator = 0
        }
        if let notifyPort {
            IONotificationPortDestroy(notifyPort)
            self.notifyPort = nil
        }
    }

    private func drainIterator(_ iterator: io_iterator_t) {
        while case let svc = IOIteratorNext(iterator), svc != 0 {
            IOObjectRelease(svc)
        }
    }

    private func handleMatchedServices(_ iterator: io_iterator_t) {
        while case let svc = IOIteratorNext(iterator), svc != 0 {
            IOObjectRelease(svc)
        }
        if isRunning {
            scanExistingDevices()
        }
    }

    private func handleTerminatedServices(_ iterator: io_iterator_t) {
        var sawActiveLocation = false
        while case let svc = IOIteratorNext(iterator), svc != 0 {
            let loc = Self.readUInt32Prop(svc, kUSBDevicePropertyLocationID) ?? 0
            if loc != 0 && loc == activeLocationID {
                sawActiveLocation = true
            }
            IOObjectRelease(svc)
        }
        if sawActiveLocation {
            teardownActiveConnection(reason: "Keyspan adapter disconnected")
            if isRunning {
                scanExistingDevices()
            }
        }
    }

    private func scanExistingDevices() {
        guard isRunning else { return }
        if hostInterface != nil { return }

        let devices = Self.probeConnectedDevices()
        if let active = devices.first(where: { $0.isActive }) {
            if let svc = Self.findDeviceService(locationID: active.locationID, productID: active.productID) {
                defer { IOObjectRelease(svc) }
                if let err = attachActiveDeviceSync(service: svc, pid: active.productID, bcdDevice: active.bcdDevice, locationID: active.locationID) {
                    currentSnapshot.phase = .error
                    currentSnapshot.statusMessage = err.localizedDescription
                    publishSnapshotLocked()
                }
            }
            return
        }

        if let pre = devices.first(where: { $0.isPreEnumeration }) {
            currentSnapshot.phase = .firmwareLoading
            currentSnapshot.vendorID = pre.vendorID
            currentSnapshot.productID = pre.productID
            currentSnapshot.bcdDevice = pre.bcdDevice
            currentSnapshot.locationID = pre.locationID
            currentSnapshot.modelName = "Keyspan EZ-USB (Pre-Enumeration)"
            currentSnapshot.statusMessage = String(format: "Uploading firmware to PID 0x%04X…", pre.productID)
            publishSnapshotLocked()

            if let svc = Self.findDeviceService(locationID: pre.locationID, productID: pre.productID) {
                defer { IOObjectRelease(svc) }
                do {
                    try uploadFirmwareSync(service: svc, pid: pre.productID)
                    currentSnapshot.phase = .waitingRenumeration
                    currentSnapshot.statusMessage = "Firmware uploaded; waiting for USB re-enumeration…"
                    publishSnapshotLocked()
                } catch {
                    currentSnapshot.phase = .error
                    currentSnapshot.statusMessage = "Firmware upload failed: \(error.localizedDescription)"
                    log("Firmware upload error: \(error.localizedDescription)")
                    publishSnapshotLocked()
                }
            }
        } else {
            currentSnapshot = KeyspanDeviceSnapshot()
            publishSnapshotLocked()
        }
    }

    // MARK: - EZ-USB Firmware Upload

    private func uploadFirmwareSync(service: io_service_t, pid: UInt16) throws {
        var count: Int = 0
        guard let records = keyspan_firmware_for_pre_pid(pid, &count), count > 0 else {
            throw NSError(domain: "KeyspanUSB", code: Int(kIOReturnUnsupported), userInfo: [NSLocalizedDescriptionKey: "No firmware for PID 0x\(String(pid, radix: 16))"])
        }

        let dev = try IOUSBHostDevice(__ioService: service, options: [], queue: ioQueue, interestHandler: nil)
        defer { dev.destroy() }

        func writeEZUSB(address: UInt16, bytes: UnsafePointer<UInt8>, length: Int) throws {
            let data = NSMutableData(bytes: bytes, length: length)
            let req = IOUSBDeviceRequest(
                bmRequestType: 0x40, /* Host-to-device | Vendor | Device */
                bRequest: UInt8(KEYSPAN_EZUSB_FIRMWARE_LOAD_REQ),
                wValue: address,
                wIndex: 0,
                wLength: UInt16(length)
            )
            var transferred: UInt = 0
            try dev.__send(req, data: data, bytesTransferred: &transferred, completionTimeout: 5.0)
        }

        var cpuReset: UInt8 = 1
        try writeEZUSB(address: UInt16(KEYSPAN_EZUSB_CPUCS_ADDR), bytes: &cpuReset, length: 1)

        for i in 0..<count {
            var rec = records[i]
            try withUnsafePointer(to: &rec.data) { tuplePtr in
                let ptr = UnsafeRawPointer(tuplePtr).assumingMemoryBound(to: UInt8.self)
                try writeEZUSB(address: rec.address, bytes: ptr, length: Int(rec.length))
            }
        }

        cpuReset = 0
        try writeEZUSB(address: UInt16(KEYSPAN_EZUSB_CPUCS_ADDR), bytes: &cpuReset, length: 1)
        log("Uploaded \(count) EZ-USB firmware records to PID 0x\(String(format: "%04X", pid)); device re-enumerating.")
    }

    // MARK: - Active Device Setup

    private func attachActiveDeviceSync(service: io_service_t, pid: UInt16, bcdDevice: UInt16, locationID: UInt32) -> Error? {
        guard let profilePtr = keyspan_profile_for_active_pid(pid) else {
            return NSError(domain: "KeyspanUSB", code: Int(kIOReturnUnsupported), userInfo: [NSLocalizedDescriptionKey: "Unsupported active PID 0x\(String(pid, radix: 16))"])
        }
        let profile = profilePtr.pointee
        let modelName = String(cString: profile.modelName)

        do {
            let dev = try IOUSBHostDevice(__ioService: service, options: [], queue: ioQueue, interestHandler: nil)
            let currentCfg = dev.configurationDescriptor?.pointee.bConfigurationValue ?? 0
            if currentCfg != 1 {
                log("Selecting USB Configuration 1 (was \(currentCfg)) on \(modelName)…")
                try dev.__configure(withValue: 1, matchInterfaces: true)
            }

            var ifaceService: io_service_t = 0
            let deadline = Date().addingTimeInterval(2.5)
            while Date() < deadline {
                if let found = Self.findInterface0Child(of: service) {
                    ifaceService = found
                    break
                }
                Thread.sleep(forTimeInterval: 0.1)
            }

            guard ifaceService != 0 else {
                dev.destroy()
                return NSError(domain: "KeyspanUSB", code: Int(kIOReturnNotFound), userInfo: [NSLocalizedDescriptionKey: "Interface 0 did not appear under Config 1"])
            }
            defer { IOObjectRelease(ifaceService) }

            let iface = try IOUSBHostInterface(__ioService: ifaceService, options: [], queue: ioQueue, interestHandler: nil)

            self.hostDevice = dev
            self.hostInterface = iface
            self.activeProfile = profile
            self.activeLocationID = locationID

            let statPipe = try iface.copyPipe(withAddress: Int(profile.instatEndpoint))
            try? statPipe.clearStall()
            self.instatPipe = statPipe
            self.instatBuffer = NSMutableData(length: Int(KEYSPAN_MAX_USB_PACKET_LEN))

            var createdPorts: [PortRuntime] = []
            for p in 0..<Int(profile.numPorts) {
                let port = PortRuntime(index: p, profile: profile)
                let inBase = p == 0 ? profile.indatEndpoints.0 : profile.indatEndpoints.1
                let outBase = p == 0 ? profile.outdatEndpoints.0 : profile.outdatEndpoints.1
                let ackAddr = p == 0 ? profile.inackEndpoints.0 : profile.inackEndpoints.1
                let ctrlAddr = p == 0 ? profile.outcontEndpoints.0 : profile.outcontEndpoints.1

                let in0 = try iface.copyPipe(withAddress: Int(inBase))
                try? in0.clearStall()
                port.inPipes[0] = in0
                port.inBuffers.append(NSMutableData(length: Int(KEYSPAN_MAX_USB_PACKET_LEN))!)

                if profile.indatFlip != 0 {
                    let in1 = try iface.copyPipe(withAddress: Int(inBase) + 1)
                    try? in1.clearStall()
                    port.inPipes[1] = in1
                    port.inBuffers.append(NSMutableData(length: Int(KEYSPAN_MAX_USB_PACKET_LEN))!)
                }

                let out0 = try iface.copyPipe(withAddress: Int(outBase))
                try? out0.clearStall()
                port.outPipes[0] = out0

                if profile.outdatFlip != 0 {
                    let out1 = try iface.copyPipe(withAddress: Int(outBase) + 1)
                    try? out1.clearStall()
                    port.outPipes[1] = out1
                }

                let ackP = try iface.copyPipe(withAddress: Int(ackAddr))
                try? ackP.clearStall()
                port.inAckPipe = ackP
                port.inAckBuffer = NSMutableData(length: Int(KEYSPAN_MAX_USB_PACKET_LEN))

                let ctrlP = try iface.copyPipe(withAddress: Int(ctrlAddr))
                try? ctrlP.clearStall()
                port.outCtrlPipe = ctrlP

                try setupPTY(for: port)
                port.active = true
                createdPorts.append(port)
            }

            self.ports = createdPorts

            // Start EP 0x87 status loop
            submitStatusRead()

            // Activate both ports on hardware first (sets resetDataToggle=0xff), then start RX + ACK loops
            for port in createdPorts {
                sendPortControl(port, resetMode: 1, includeClocking: true)
                for idx in 0..<port.inBuffers.count {
                    submitPortRxRead(port, bufferIndex: idx)
                }
                submitPortAckRead(port)
            }

            startTermiosSyncTimer()

            currentSnapshot.phase = .connected
            currentSnapshot.modelName = modelName
            currentSnapshot.vendorID = UInt16(KEYSPAN_VENDOR_ID)
            currentSnapshot.productID = pid
            currentSnapshot.bcdDevice = bcdDevice
            currentSnapshot.locationID = locationID
            currentSnapshot.statusMessage = "\(modelName) online — 2 serial PTY ports active"
            publishSnapshotLocked()

            log("Attached \(modelName) (PID 0x\(String(format: "%04X", pid))). Ports: \(createdPorts.map { $0.symlinkPath }.joined(separator: ", "))")
            return nil
        } catch {
            teardownActiveConnection(reason: "Attach failed: \(error.localizedDescription)")
            return error
        }
    }

    private func teardownActiveConnection(reason: String) {
        termTimer?.cancel()
        termTimer = nil

        for port in ports {
            port.active = false
            sendPortControl(port, resetMode: 2, includeClocking: false)
            port.readSource?.cancel()
            port.readSource = nil

            for pipe in port.inPipes { try? pipe?.__abort(with: .synchronous) }
            for pipe in port.outPipes { try? pipe?.__abort(with: .synchronous) }
            try? port.inAckPipe?.__abort(with: .synchronous)
            try? port.outCtrlPipe?.__abort(with: .synchronous)

            if port.masterFD >= 0 { Darwin.close(port.masterFD); port.masterFD = -1 }
            if port.slaveFD >= 0 { Darwin.close(port.slaveFD); port.slaveFD = -1 }
            unlink(port.symlinkPath)
        }
        ports.removeAll()

        try? instatPipe?.__abort(with: .synchronous)
        instatPipe = nil
        instatBuffer = nil

        hostInterface?.destroy()
        hostInterface = nil
        hostDevice?.destroy()
        hostDevice = nil
        activeProfile = nil
        activeLocationID = 0

        currentSnapshot = KeyspanDeviceSnapshot()
        currentSnapshot.statusMessage = reason
        publishSnapshotLocked()
    }

    // MARK: - PTY Management

    private func setupPTY(for port: PortRuntime) throws {
        var master: Int32 = -1
        var slave: Int32 = -1
        var nameBuf = [CChar](repeating: 0, count: 1024)

        guard openpty(&master, &slave, &nameBuf, nil, nil) == 0 else {
            throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO)
        }

        var tio = termios()
        tcgetattr(slave, &tio)
        cfmakeraw(&tio)
        cfsetspeed(&tio, 9600)
        tio.c_cflag = (tio.c_cflag & ~tcflag_t(CSIZE | PARENB | CSTOPB)) | tcflag_t(CS8 | CREAD | CLOCAL)
        tcsetattr(slave, TCSANOW, &tio)

        port.lastTermiosBaud = 9600
        port.lastTermiosCflag = tio.c_cflag
        port.lastTermiosIflag = tio.c_iflag

        let flags = fcntl(master, F_GETFL, 0)
        if flags >= 0 {
            _ = fcntl(master, F_SETFL, flags | O_NONBLOCK)
        }

        let slavePath = String(decoding: nameBuf.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self)
        port.masterFD = master
        port.slaveFD = slave
        port.slavePath = slavePath
        port.snapshot.ptySlavePath = slavePath

        unlink(port.symlinkPath)
        if symlink(slavePath, port.symlinkPath) != 0 {
            log("Warning: could not create symlink \(port.symlinkPath) -> \(slavePath)")
        }

        let source = DispatchSource.makeReadSource(fileDescriptor: master, queue: queue)
        source.setEventHandler { [weak self, weak port] in
            guard let self, let port, port.active else { return }
            self.drainPTYMaster(port)
        }
        source.resume()
        port.readSource = source
    }

    private func drainPTYMaster(_ port: PortRuntime) {
        var buf = [UInt8](repeating: 0, count: 512)
        while true {
            let n = Darwin.read(port.masterFD, &buf, buf.count)
            if n > 0 {
                let data = Data(buf[0..<n])
                sendPayload(on: port, data: data)
            } else {
                break
            }
        }
    }

    private func startTermiosSyncTimer() {
        termTimer?.cancel()
        let timer = DispatchSource.makeTimerSource(queue: queue)
        timer.schedule(deadline: .now() + .milliseconds(150), repeating: .milliseconds(150))
        timer.setEventHandler { [weak self] in
            self?.pollTermiosChanges()
        }
        timer.resume()
        termTimer = timer
    }

    private func pollTermiosChanges() {
        var changed = false
        for port in ports where port.active && port.slaveFD >= 0 {
            var tio = termios()
            guard tcgetattr(port.slaveFD, &tio) == 0 else { continue }
            let speed = cfgetospeed(&tio)
            if speed == port.lastTermiosBaud && tio.c_cflag == port.lastTermiosCflag && tio.c_iflag == port.lastTermiosIflag {
                continue
            }
            port.lastTermiosBaud = speed
            port.lastTermiosCflag = tio.c_cflag
            port.lastTermiosIflag = tio.c_iflag

            let newBaud = UInt32(clamping: speed)
            let baudChanged = newBaud > 0 && newBaud != port.config.baudRate
            if baudChanged {
                port.config.baudRate = newBaud
                port.snapshot.baudRate = newBaud
            }

            switch tio.c_cflag & tcflag_t(CSIZE) {
            case tcflag_t(CS5): port.config.dataBits = 5
            case tcflag_t(CS6): port.config.dataBits = 6
            case tcflag_t(CS7): port.config.dataBits = 7
            default:            port.config.dataBits = 8
            }
            port.snapshot.dataBits = port.config.dataBits

            port.config.stopBitsHalf = (tio.c_cflag & tcflag_t(CSTOPB)) != 0 ? 4 : 2
            port.snapshot.stopBitsHalf = port.config.stopBitsHalf

            if (tio.c_cflag & tcflag_t(PARENB)) != 0 {
                let isOdd = (tio.c_cflag & tcflag_t(PARODD)) != 0
                port.config.parity = isOdd ? KEYSPAN_PARITY_ODD : KEYSPAN_PARITY_EVEN
                port.snapshot.parity = isOdd ? .odd : .even
            } else {
                port.config.parity = KEYSPAN_PARITY_NONE
                port.snapshot.parity = .none
            }

            let ctsFlow = (tio.c_cflag & tcflag_t(CRTSCTS)) != 0
            let xonFlow = (tio.c_iflag & tcflag_t(IXON | IXOFF)) != 0
            port.config.ctsFlowControl = ctsFlow
            port.config.xonFlowControl = xonFlow
            port.snapshot.flowControl = ctsFlow ? .ctsRts : (xonFlow ? .xonXoff : .none)

            sendPortControl(port, resetMode: 0, includeClocking: baudChanged)
            changed = true
        }
        if changed {
            publishSnapshotLocked()
        }
    }

    // MARK: - USB Data & Control Transfers

    private func sendPortControl(_ port: PortRuntime, resetMode: UInt8, includeClocking: Bool) {
        guard let ctrlPipe = port.outCtrlPipe else { return }
        let msgData: NSMutableData
        if port.profile.msgFormat == KEYSPAN_MSG_USA26 {
            var msg = KeyspanUSA26PortControlMessage()
            keyspan_build_usa26_control(&port.config, resetMode, includeClocking, &msg)
            msgData = withUnsafeBytes(of: &msg) { NSMutableData(bytes: $0.baseAddress!, length: $0.count) }
        } else {
            var msg = KeyspanUSA28PortControlMessage()
            keyspan_build_usa28_control(&port.config, UInt8(port.index), resetMode, &msg)
            msgData = withUnsafeBytes(of: &msg) { NSMutableData(bytes: $0.baseAddress!, length: $0.count) }
        }
        var xfer: UInt = 0
        do {
            try ctrlPipe.__sendIORequest(with: msgData, bytesTransferred: &xfer, completionTimeout: 1.0)
        } catch {
            log("Port \(port.index + 1) control write error: \(error.localizedDescription)")
        }
    }

    private func sendPayload(on port: PortRuntime, data: Data) {
        let maxChunk = (port.profile.msgFormat == KEYSPAN_MSG_USA28 && port.config.parity != KEYSPAN_PARITY_NONE) ? 31 : Int(KEYSPAN_MAX_TX_PAYLOAD_LEN)
        var offset = 0
        while offset < data.count {
            let end = min(offset + maxChunk, data.count)
            let slice = data[offset..<end]
            var packet = [UInt8](repeating: 0, count: Int(KEYSPAN_MAX_USB_PACKET_LEN))
            let pktLen = slice.withUnsafeBytes { rawBuf -> Int in
                guard let base = rawBuf.bindMemory(to: UInt8.self).baseAddress else { return 0 }
                return keyspan_encode_tx_packet(port.profile.msgFormat, port.config.parity, base, slice.count, &packet, packet.count)
            }
            if pktLen > 0 {
                let flip = port.outFlip
                guard let pipe = port.outPipes[flip] ?? port.outPipes[0] else {
                    log("Port \(port.index + 1) TX failed: no out pipe")
                    return
                }
                if port.profile.outdatFlip != 0 && port.outPipes[1] != nil {
                    port.outFlip = flip ^ 1
                }
                let outData = NSMutableData(bytes: packet, length: pktLen)
                let retainedOut = UncheckedBox(outData)
                let sentByteCount = UInt64(slice.count)
                do {
                    try pipe.enqueueIORequest(with: outData, completionTimeout: 5.0) { [weak self, weak port, retainedOut] status, _ in
                        _ = retainedOut
                        guard let self, let port else { return }
                        if status != kIOReturnSuccess {
                            self.log("Port \(port.index + 1) TX completion status=0x\(String(format: "%x", status))")
                            return
                        }
                        self.queue.async {
                            port.snapshot.txBytes += sentByteCount
                            port.snapshot.lastTxAt = Date()
                            self.publishSnapshotLocked()
                        }
                    }
                } catch {
                    log("Port \(port.index + 1) TX enqueue error: \(error.localizedDescription)")
                }
            }
            offset = end
        }
    }

    private func submitStatusRead() {
        guard let pipe = instatPipe, let buf = instatBuffer, isRunning else { return }
        buf.length = Int(KEYSPAN_MAX_USB_PACKET_LEN)
        do {
            try pipe.enqueueIORequest(with: buf, completionTimeout: 0) { [weak self] status, bytesTransferred in
                guard let self else { return }
                self.queue.async {
                    guard self.isRunning, let profile = self.activeProfile else { return }
                    if status == kIOReturnAborted { return }
                    if status == kIOReturnSuccess, bytesTransferred > 0, let buf = self.instatBuffer {
                        var decoded = KeyspanPortStatus()
                        let ptr = buf.bytes.assumingMemoryBound(to: UInt8.self)
                        if keyspan_decode_status_packet(profile.msgFormat, ptr, bytesTransferred, &decoded),
                           !decoded.isGlobal,
                           Int(decoded.port) < self.ports.count {
                            let port = self.ports[Int(decoded.port)]
                            port.snapshot.cts = decoded.cts
                            port.snapshot.dcd = decoded.dcd
                            port.snapshot.dsr = decoded.dsr
                            port.snapshot.ri = decoded.ri
                            port.snapshot.txOff = decoded.txOff
                            port.snapshot.txXoff = decoded.txXoff
                            port.snapshot.rxEnabled = decoded.rxEnabled
                            self.publishSnapshotLocked()
                        }
                    } else if status != kIOReturnSuccess {
                        try? self.instatPipe?.clearStall()
                    }
                    self.submitStatusRead()
                }
            }
        } catch {
            log("Failed to submit EP 0x87 status read: \(error.localizedDescription)")
        }
    }

    private func submitPortRxRead(_ port: PortRuntime, bufferIndex: Int) {
        guard port.active, bufferIndex < port.inPipes.count, let pipe = port.inPipes[bufferIndex] else { return }
        let buf = port.inBuffers[bufferIndex]
        buf.length = Int(KEYSPAN_MAX_USB_PACKET_LEN)
        do {
            try pipe.enqueueIORequest(with: buf, completionTimeout: 0) { [weak self, weak port] status, bytesTransferred in
                guard let self, let port else { return }
                self.queue.async {
                    guard port.active,
                          bufferIndex < port.inBuffers.count,
                          bufferIndex < port.inPipes.count else { return }
                    if status == kIOReturnAborted { return }
                    if status == kIOReturnSuccess, bytesTransferred > 0 {
                        var decoded = [UInt8](repeating: 0, count: Int(KEYSPAN_MAX_USB_PACKET_LEN))
                        var decodedLen: Int = 0
                        var errs = KeyspanRxErrors()
                        let rxBuf = port.inBuffers[bufferIndex]
                        let rawPtr = rxBuf.bytes.assumingMemoryBound(to: UInt8.self)
                        keyspan_decode_rx_packet(port.profile.msgFormat, port.config.parity, rawPtr, bytesTransferred, &decoded, decoded.count, &decodedLen, &errs)

                        if errs.overrun || errs.parity || errs.framing || errs.gotBreak {
                            port.snapshot.errorCount += 1
                        }
                        if decodedLen > 0 {
                            port.snapshot.rxBytes += UInt64(decodedLen)
                            port.snapshot.lastRxAt = Date()
                            if port.loopbackCaptureActive {
                                port.loopbackCapturedData.append(decoded, count: decodedLen)
                                port.loopbackSemaphore?.signal()
                            } else if port.masterFD >= 0 {
                                _ = decoded.withUnsafeBytes { ptr in
                                    Darwin.write(port.masterFD, ptr.baseAddress, decodedLen)
                                }
                            }
                            self.publishSnapshotLocked()
                        }
                    } else if status != kIOReturnSuccess {
                        self.log("Port \(port.index + 1) RX[\(bufferIndex)] status=0x\(String(format: "%x", status))")
                        try? port.inPipes[bufferIndex]?.clearStall()
                    }
                    self.submitPortRxRead(port, bufferIndex: bufferIndex)
                }
            }
        } catch {
            log("Port \(port.index + 1) RX submit failed: \(error.localizedDescription)")
        }
    }

    private func submitPortAckRead(_ port: PortRuntime) {
        guard port.active, let pipe = port.inAckPipe, let buf = port.inAckBuffer else { return }
        buf.length = Int(KEYSPAN_MAX_USB_PACKET_LEN)
        try? pipe.enqueueIORequest(with: buf, completionTimeout: 0) { [weak self, weak port] status, _ in
            guard let self, let port else { return }
            self.queue.async {
                guard port.active, status != kIOReturnAborted else { return }
                if status != kIOReturnSuccess { try? port.inAckPipe?.clearStall() }
                self.submitPortAckRead(port)
            }
        }
    }

    // MARK: - Registry Helpers

    private static func readIntProp(_ service: io_service_t, _ key: String) -> Int? {
        IORegistryEntryCreateCFProperty(service, key as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue() as? Int
    }

    private static func readUInt32Prop(_ service: io_service_t, _ key: String) -> UInt32? {
        if let n = IORegistryEntryCreateCFProperty(service, key as CFString, kCFAllocatorDefault, 0)?.takeRetainedValue() as? NSNumber {
            return n.uint32Value
        }
        return nil
    }

    private static func findDeviceService(locationID: UInt32, productID: UInt16) -> io_service_t? {
        guard let matching = IOServiceMatching("IOUSBHostDevice") else { return nil }

        var iter: io_iterator_t = 0
        guard IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iter) == KERN_SUCCESS else { return nil }
        defer { IOObjectRelease(iter) }

        while case let svc = IOIteratorNext(iter), svc != 0 {
            let vid = readIntProp(svc, kUSBVendorID) ?? 0
            let pid = readIntProp(svc, kUSBProductID) ?? 0
            let loc = readUInt32Prop(svc, kUSBDevicePropertyLocationID) ?? 0
            if vid == Int(KEYSPAN_VENDOR_ID) && pid == Int(productID) && (locationID == 0 || loc == locationID) {
                return svc
            }
            IOObjectRelease(svc)
        }
        return nil
    }

    private static func findInterface0Child(of deviceService: io_service_t) -> io_service_t? {
        var iter: io_iterator_t = 0
        guard IORegistryEntryGetChildIterator(deviceService, kIOServicePlane, &iter) == KERN_SUCCESS else {
            return nil
        }
        defer { IOObjectRelease(iter) }

        while case let child = IOIteratorNext(iter), child != 0 {
            if IOObjectConformsTo(child, "IOUSBHostInterface") != 0 {
                let ifNum = readIntProp(child, kUSBInterfaceNumber) ?? 0
                if ifNum == 0 {
                    return child
                }
            }
            IOObjectRelease(child)
        }
        return nil
    }

    // MARK: - Logging & Publishing

    private func publishSnapshotLocked() {
        currentSnapshot.ports = ports.map { $0.snapshot }
        let snap = currentSnapshot
        onSnapshot?(snap)
    }

    private func log(_ message: String) {
        onLog?(KeyspanLogEntry(message: message))
    }
}

private extension Data {
    func hexStringPreview(limit: Int = 16) -> String {
        prefix(limit).map { String(format: "%02x", $0) }.joined(separator: " ") + (count > limit ? "…" : "")
    }
}
