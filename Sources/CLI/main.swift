import Darwin
import Foundation

enum CLIMode {
    case probe
    case loadFirmware
    case loopbackTest
    case bridge
}

func parseArgs() -> CLIMode {
    let args = Set(CommandLine.arguments.dropFirst())
    if args.contains("--probe") { return .probe }
    if args.contains("--load-firmware") { return .loadFirmware }
    if args.contains("--loopback-test") { return .loopbackTest }
    if args.contains("--help") || args.contains("-h") {
        print("""
        keyspan-usa28-bridge (v1.3.7)
        Usage:
          keyspan-usa28-bridge [--probe | --load-firmware | --loopback-test | --bridge]

          --probe          List connected Keyspan USB devices (pre-enum or active)
          --load-firmware  Upload EZ-USB firmware and wait for re-enumeration
          --loopback-test  Load firmware if needed, run hardware loopback on Port 1 & 2
          --bridge         Run persistent USB-to-PTY bridge (/tmp/cu.KeyspanUSA28-1, -2)
        """)
        exit(0)
    }
    return .bridge
}

let mode = parseArgs()

switch mode {
case .probe:
    let found = KeyspanUSBController.probeConnectedDevices()
    if found.isEmpty {
        print("No Keyspan USB devices found (VID 0x06CD).")
        exit(1)
    }
    for d in found {
        print(d.description)
    }
    exit(0)

case .loadFirmware:
    let controller = KeyspanUSBController()
    controller.onLog = { print("[keyspan] \($0.message)") }
    switch controller.loadFirmwareIfNeededAndWait(timeoutSeconds: 12.0) {
    case .success(let dev):
        print("Ready: \(dev.description)")
        exit(0)
    case .failure(let err):
        fputs("Error: \(err.localizedDescription)\n", stderr)
        exit(1)
    }

case .loopbackTest:
    let controller = KeyspanUSBController()
    controller.onLog = { print("[keyspan] \($0.message)") }

    switch controller.loadFirmwareIfNeededAndWait(timeoutSeconds: 12.0) {
    case .success(let dev):
        print("Device ready: \(dev.description)")
    case .failure(let err):
        fputs("Firmware load failed: \(err.localizedDescription)\n", stderr)
        exit(1)
    }

    if let err = controller.connectSyncOnce(timeoutSeconds: 8.0) {
        fputs("Connect failed: \(err.localizedDescription)\n", stderr)
        exit(1)
    }

    // Give EP 0x87 a brief moment to deliver initial status packet
    Thread.sleep(forTimeInterval: 0.2)
    let snap = controller.currentDeviceSnapshot()
    print("Attached: \(snap.modelName) | Ports: \(snap.ports.map { $0.symlinkPath }.joined(separator: ", "))")

    final class LoopbackBox: @unchecked Sendable {
        var value: KeyspanLoopbackResult?
    }

    var allPassed = true
    for portIdx in 0..<snap.ports.count {
        let sem = DispatchSemaphore(value: 0)
        let box = LoopbackBox()
        controller.runHardwareLoopbackTest(portIndex: portIdx) { res in
            box.value = res
            sem.signal()
        }
        _ = sem.wait(timeout: .now() + 5.0)
        if let r = box.value {
            print("Port \(portIdx + 1): \(r.passed ? "PASS" : "FAIL") — \(r.detail)")
            if !r.passed { allPassed = false }
        } else {
            print("Port \(portIdx + 1): FAIL — Timed out")
            allPassed = false
        }
    }

    controller.stop()
    exit(allPassed ? 0 : 1)

case .bridge:
    let controller = KeyspanUSBController()
    controller.onLog = { print("[keyspan] \($0.message)") }
    controller.start()

    signal(SIGINT, SIG_IGN)
    signal(SIGTERM, SIG_IGN)

    let sigInt = DispatchSource.makeSignalSource(signal: SIGINT, queue: .main)
    let sigTerm = DispatchSource.makeSignalSource(signal: SIGTERM, queue: .main)
    let shutdown: () -> Void = {
        print("\nShutting down bridge…")
        controller.stop()
        exit(0)
    }
    sigInt.setEventHandler(handler: shutdown)
    sigTerm.setEventHandler(handler: shutdown)
    sigInt.resume()
    sigTerm.resume()

    dispatchMain()
}
