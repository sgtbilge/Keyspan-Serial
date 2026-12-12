import SwiftUI

struct DriverStatusView: View {
    let viewModel: KeyspanViewModel

    var body: some View {
        GroupBox {
            HStack(alignment: .center, spacing: 16) {
                VStack(alignment: .leading, spacing: 6) {
                    HStack(spacing: 8) {
                        Circle()
                            .fill(phaseColor)
                            .frame(width: 10, height: 10)
                        Text(viewModel.deviceSnapshot.modelName)
                            .font(.headline)
                        if viewModel.deviceSnapshot.vendorID != 0 {
                            Text(String(format: "0x%04X:0x%04X (bcd 0x%04X)",
                                        viewModel.deviceSnapshot.vendorID,
                                        viewModel.deviceSnapshot.productID,
                                        viewModel.deviceSnapshot.bcdDevice))
                                .font(.caption.monospaced())
                                .foregroundStyle(.secondary)
                        }
                    }

                    Text(viewModel.deviceSnapshot.statusMessage)
                        .font(.subheadline)
                        .foregroundStyle(.secondary)

                    HStack(spacing: 8) {
                        Image(systemName: "puzzlepiece.extension")
                            .foregroundStyle(.secondary)
                        Text("DriverKit (.dext): \(viewModel.driverManager.state.rawValue)")
                            .font(.caption)
                            .foregroundStyle(.secondary)
                        if let err = viewModel.driverManager.lastError {
                            Text("• \(err)")
                                .font(.caption)
                                .foregroundStyle(.orange)
                                .lineLimit(1)
                        }
                    }
                }

                Spacer()

                VStack(alignment: .trailing, spacing: 8) {
                    HStack(spacing: 8) {
                        Button(viewModel.bridgeRunning ? "Stop User-Space Bridge" : "Start User-Space Bridge") {
                            viewModel.toggleBridge()
                        }
                        .buttonStyle(.borderedProminent)
                        .tint(viewModel.bridgeRunning ? .red : .accentColor)

                        Button("Install DriverKit") {
                            viewModel.driverManager.activate()
                        }
                        .buttonStyle(.bordered)

                        Button("Uninstall") {
                            viewModel.driverManager.deactivate()
                        }
                        .buttonStyle(.bordered)
                    }

                    Text("User-Space Bridge works immediately with SIP enabled; DriverKit requires Apple entitlements or SIP dev mode.")
                        .font(.caption2)
                        .foregroundStyle(.tertiary)
                }
            }
            .padding(4)
        }
    }

    private var phaseColor: Color {
        switch viewModel.deviceSnapshot.phase {
        case .connected: return .green
        case .firmwareLoading, .waitingRenumeration: return .orange
        case .error: return .red
        case .disconnected: return .gray
        }
    }
}
