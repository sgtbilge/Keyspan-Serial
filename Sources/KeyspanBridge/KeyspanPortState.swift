import Foundation

public enum KeyspanParityOption: UInt32, CaseIterable, Identifiable, Sendable {
    case none = 0
    case odd = 1
    case even = 2
    case mark = 3
    case space = 4

    public var id: UInt32 { rawValue }

    public var label: String {
        switch self {
        case .none: return "None"
        case .odd: return "Odd"
        case .even: return "Even"
        case .mark: return "Mark"
        case .space: return "Space"
        }
    }

    public var shortCode: String {
        switch self {
        case .none: return "N"
        case .odd: return "O"
        case .even: return "E"
        case .mark: return "M"
        case .space: return "S"
        }
    }
}

public enum KeyspanFlowControlOption: String, CaseIterable, Identifiable, Sendable {
    case none = "None"
    case ctsRts = "Hardware (CTS/RTS)"
    case xonXoff = "Software (XON/XOFF)"

    public var id: String { rawValue }
}

public struct KeyspanPortSnapshot: Identifiable, Sendable, Equatable {
    public let id: Int
    public let portName: String
    public var ptySlavePath: String
    public var symlinkPath: String
    public var isOpenByClient: Bool
    public var baudRate: UInt32
    public var dataBits: UInt8
    public var stopBitsHalf: UInt8
    public var parity: KeyspanParityOption
    public var flowControl: KeyspanFlowControlOption

    public var dtr: Bool
    public var rts: Bool
    public var breakOn: Bool
    public var loopbackMode: Bool

    public var cts: Bool
    public var dcd: Bool
    public var dsr: Bool
    public var ri: Bool
    public var txOff: Bool
    public var txXoff: Bool
    public var rxEnabled: Bool

    public var txBytes: UInt64
    public var rxBytes: UInt64
    public var errorCount: UInt64
    public var lastTxAt: Date?
    public var lastRxAt: Date?

    public init(id: Int) {
        self.id = id
        self.portName = "Port \(id + 1) (DIN-8)"
        self.ptySlavePath = ""
        self.symlinkPath = "/tmp/cu.KeyspanUSA28-\(id + 1)"
        self.isOpenByClient = false
        self.baudRate = 9600
        self.dataBits = 8
        self.stopBitsHalf = 2
        self.parity = .none
        self.flowControl = .none
        self.dtr = false
        self.rts = false
        self.breakOn = false
        self.loopbackMode = false
        self.cts = false
        self.dcd = false
        self.dsr = false
        self.ri = false
        self.txOff = false
        self.txXoff = false
        self.rxEnabled = false
        self.txBytes = 0
        self.rxBytes = 0
        self.errorCount = 0
        self.lastTxAt = nil
        self.lastRxAt = nil
    }

    public var framingSummary: String {
        let stopStr: String
        switch stopBitsHalf {
        case 3: stopStr = "1.5"
        case 4: stopStr = "2"
        default: stopStr = "1"
        }
        return "\(baudRate) \(dataBits)\(parity.shortCode)\(stopStr)"
    }
}

public enum KeyspanConnectionPhase: String, Sendable, Equatable {
    case disconnected = "Disconnected"
    case firmwareLoading = "Uploading EZ-USB Firmware"
    case waitingRenumeration = "Re-enumerating"
    case connected = "Active"
    case error = "Error"
}

public struct KeyspanDeviceSnapshot: Sendable, Equatable {
    public var phase: KeyspanConnectionPhase
    public var modelName: String
    public var vendorID: UInt16
    public var productID: UInt16
    public var bcdDevice: UInt16
    public var locationID: UInt32
    public var statusMessage: String
    public var ports: [KeyspanPortSnapshot]

    public init() {
        self.phase = .disconnected
        self.modelName = "No Adapter Connected"
        self.vendorID = 0
        self.productID = 0
        self.bcdDevice = 0
        self.locationID = 0
        self.statusMessage = "Waiting for Keyspan USA-28 / USA-28X…"
        self.ports = [KeyspanPortSnapshot(id: 0), KeyspanPortSnapshot(id: 1)]
    }
}
