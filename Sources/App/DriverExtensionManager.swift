import Foundation
import SystemExtensions

@MainActor
@Observable
public final class DriverExtensionManager: NSObject, OSSystemExtensionRequestDelegate {
    public enum ExtensionState: String {
        case idle = "Not Activated"
        case requesting = "Requesting Activation…"
        case needsApproval = "Needs User Approval in System Settings"
        case active = "Active"
        case deactivating = "Deactivating…"
        case deactivated = "Deactivated"
        case failed = "Activation Failed"
    }

    public static let driverBundleID = "com.triangulum-research.KeyspanUSA28.Driver"

    public private(set) var state: ExtensionState = .idle
    public private(set) var statusDetail: String = "DriverKit extension bundled at Contents/Library/SystemExtensions."
    public private(set) var lastError: String?

    private var activeRequest: OSSystemExtensionRequest?

    public func activate() {
        lastError = nil
        state = .requesting
        statusDetail = "Submitting activation request for \(Self.driverBundleID)…"
        let req = OSSystemExtensionRequest.activationRequest(
            forExtensionWithIdentifier: Self.driverBundleID,
            queue: .main
        )
        req.delegate = self
        activeRequest = req
        OSSystemExtensionManager.shared.submitRequest(req)
    }

    public func deactivate() {
        lastError = nil
        state = .deactivating
        statusDetail = "Submitting deactivation request for \(Self.driverBundleID)…"
        let req = OSSystemExtensionRequest.deactivationRequest(
            forExtensionWithIdentifier: Self.driverBundleID,
            queue: .main
        )
        req.delegate = self
        activeRequest = req
        OSSystemExtensionManager.shared.submitRequest(req)
    }

    // MARK: - OSSystemExtensionRequestDelegate

    nonisolated public func request(
        _ request: OSSystemExtensionRequest,
        actionForReplacingExtension existing: OSSystemExtensionProperties,
        withExtension ext: OSSystemExtensionProperties
    ) -> OSSystemExtensionRequest.ReplacementAction {
        return .replace
    }

    nonisolated public func requestNeedsUserApproval(_ request: OSSystemExtensionRequest) {
        Task { @MainActor in
            self.state = .needsApproval
            self.statusDetail = "Approve the Keyspan USA-28 Driver in System Settings → General → Login Items & Extensions → Driver Extensions."
        }
    }

    nonisolated public func request(
        _ request: OSSystemExtensionRequest,
        didFinishWithResult result: OSSystemExtensionRequest.Result
    ) {
        Task { @MainActor in
            self.activeRequest = nil
            switch result {
            case .completed:
                if self.state == .deactivating {
                    self.state = .deactivated
                    self.statusDetail = "DriverKit extension deactivated."
                } else {
                    self.state = .active
                    self.statusDetail = "DriverKit extension is active and ready for Keyspan hardware."
                }
            case .willCompleteAfterReboot:
                self.state = .active
                self.statusDetail = "DriverKit operation will complete after reboot."
            @unknown default:
                self.state = .active
                self.statusDetail = "DriverKit request completed."
            }
        }
    }

    nonisolated public func request(
        _ request: OSSystemExtensionRequest,
        didFailWithError error: Error
    ) {
        Task { @MainActor in
            self.activeRequest = nil
            self.state = .failed
            let nsErr = error as NSError
            self.lastError = "\(nsErr.localizedDescription) (domain=\(nsErr.domain), code=\(nsErr.code))"
            self.statusDetail = "DriverKit activation requires Apple DriverKit entitlements or SIP disabled + 'systemextensionsctl developer on'. Use the User-Space Bridge below with SIP enabled."
        }
    }
}
