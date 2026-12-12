import AppKit
import Foundation

@MainActor
@Observable
public final class KeyspanViewModel {
    public let driverManager = DriverExtensionManager()
    private let usbController = KeyspanUSBController()

    public private(set) var bridgeRunning = false
    public private(set) var deviceSnapshot = KeyspanDeviceSnapshot()
    public private(set) var logs: [KeyspanLogEntry] = []
    public private(set) var loopbackResults: [Int: KeyspanLoopbackResult] = [:]
    public private(set) var runningLoopbackPort: Int?

    public init() {
        usbController.onSnapshot = { [weak self] snapshot in
            Task { @MainActor [weak self] in
                self?.deviceSnapshot = snapshot
            }
        }
        usbController.onLog = { [weak self] entry in
            Task { @MainActor [weak self] in
                self?.appendLog(entry)
            }
        }
    }

    public func startBridge() {
        guard !bridgeRunning else { return }
        bridgeRunning = true
        usbController.start()
    }

    public func stopBridge() {
        guard bridgeRunning else { return }
        bridgeRunning = false
        usbController.stop()
    }

    public func toggleBridge() {
        if bridgeRunning {
            stopBridge()
        } else {
            startBridge()
        }
    }

    public func setBaudRate(_ baud: UInt32, portIndex: Int) {
        usbController.updatePort(portIndex: portIndex, baudRate: baud)
    }

    public func setDataBits(_ bits: UInt8, portIndex: Int) {
        usbController.updatePort(portIndex: portIndex, dataBits: bits)
    }

    public func setStopBitsHalf(_ half: UInt8, portIndex: Int) {
        usbController.updatePort(portIndex: portIndex, stopBitsHalf: half)
    }

    public func setParity(_ parity: KeyspanParityOption, portIndex: Int) {
        usbController.updatePort(portIndex: portIndex, parity: parity)
    }

    public func setFlowControl(_ flow: KeyspanFlowControlOption, portIndex: Int) {
        usbController.updatePort(portIndex: portIndex, flowControl: flow)
    }

    public func setDTR(_ enabled: Bool, portIndex: Int) {
        usbController.updatePort(portIndex: portIndex, dtr: enabled)
    }

    public func setRTS(_ enabled: Bool, portIndex: Int) {
        usbController.updatePort(portIndex: portIndex, rts: enabled)
    }

    public func setLoopback(_ enabled: Bool, portIndex: Int) {
        usbController.updatePort(portIndex: portIndex, loopbackMode: enabled)
    }

    public func sendBreak(portIndex: Int) {
        usbController.sendBreak(portIndex: portIndex, durationMs: 250)
    }

    public func runLoopbackTest(portIndex: Int) {
        guard runningLoopbackPort == nil else { return }
        runningLoopbackPort = portIndex
        usbController.runHardwareLoopbackTest(portIndex: portIndex) { [weak self] result in
            Task { @MainActor [weak self] in
                self?.runningLoopbackPort = nil
                self?.loopbackResults[portIndex] = result
            }
        }
    }

    public func copyToPasteboard(_ text: String) {
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text, forType: .string)
        appendLog(KeyspanLogEntry(message: "Copied to clipboard: \(text)"))
    }

    public func clearLogs() {
        logs.removeAll()
    }

    private func appendLog(_ entry: KeyspanLogEntry) {
        logs.append(entry)
        if logs.count > 250 {
            logs.removeFirst(logs.count - 250)
        }
    }
}
