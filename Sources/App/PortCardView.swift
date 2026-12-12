import SwiftUI

struct PortCardView: View {
    let port: KeyspanPortSnapshot
    let isConnected: Bool
    let isTesting: Bool
    let loopbackResult: KeyspanLoopbackResult?
    let viewModel: KeyspanViewModel

    private static let commonBauds: [UInt32] = [
        300, 1200, 2400, 4800, 9600, 19200, 31250, 38400, 57600, 115200, 230400
    ]

    var body: some View {
        GroupBox {
            VStack(alignment: .leading, spacing: 12) {
                HStack {
                    Label(port.portName, systemImage: "cable.connector")
                        .font(.headline)
                    Spacer()
                    Text(port.framingSummary)
                        .font(.caption.monospaced())
                        .padding(.horizontal, 8)
                        .padding(.vertical, 3)
                        .background(.quaternary, in: Capsule())
                }

                // PTY Path
                HStack(spacing: 8) {
                    Text("Device:")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                    Text(port.ptySlavePath.isEmpty ? "Not allocated" : port.symlinkPath)
                        .font(.caption.monospaced())
                        .textSelection(.enabled)
                        .lineLimit(1)
                    Spacer()
                    if !port.ptySlavePath.isEmpty {
                        Button("Copy Path") {
                            viewModel.copyToPasteboard(port.symlinkPath)
                        }
                        .controlSize(.small)
                    }
                }

                if !port.ptySlavePath.isEmpty {
                    Text("PTY slave: \(port.ptySlavePath)")
                        .font(.caption2.monospaced())
                        .foregroundStyle(.tertiary)
                }

                Divider()

                // UART Settings
                Grid(alignment: .leading, horizontalSpacing: 12, verticalSpacing: 8) {
                    GridRow {
                        Text("Baud Rate")
                            .font(.caption)
                            .foregroundStyle(.secondary)
                        Picker("Baud", selection: Binding(
                            get: { port.baudRate },
                            set: { viewModel.setBaudRate($0, portIndex: port.id) }
                        )) {
                            ForEach(Self.commonBauds, id: \.self) { rate in
                                Text("\(rate)").tag(rate)
                            }
                        }
                        .labelsHidden()
                        .disabled(!isConnected)
                    }

                    GridRow {
                        Text("Framing")
                            .font(.caption)
                            .foregroundStyle(.secondary)
                        HStack(spacing: 6) {
                            Picker("Data", selection: Binding(
                                get: { port.dataBits },
                                set: { viewModel.setDataBits($0, portIndex: port.id) }
                            )) {
                                ForEach([UInt8(5), 6, 7, 8], id: \.self) { bits in
                                    Text("\(bits)b").tag(bits)
                                }
                            }
                            .labelsHidden()
                            .frame(width: 64)

                            Picker("Parity", selection: Binding(
                                get: { port.parity },
                                set: { viewModel.setParity($0, portIndex: port.id) }
                            )) {
                                ForEach(KeyspanParityOption.allCases) { p in
                                    Text(p.label).tag(p)
                                }
                            }
                            .labelsHidden()
                            .frame(width: 86)

                            Picker("Stop", selection: Binding(
                                get: { port.stopBitsHalf },
                                set: { viewModel.setStopBitsHalf($0, portIndex: port.id) }
                            )) {
                                Text("1").tag(UInt8(2))
                                Text("1.5").tag(UInt8(3))
                                Text("2").tag(UInt8(4))
                            }
                            .labelsHidden()
                            .frame(width: 64)
                        }
                        .disabled(!isConnected)
                    }

                    GridRow {
                        Text("Flow Control")
                            .font(.caption)
                            .foregroundStyle(.secondary)
                        Picker("Flow", selection: Binding(
                            get: { port.flowControl },
                            set: { viewModel.setFlowControl($0, portIndex: port.id) }
                        )) {
                            ForEach(KeyspanFlowControlOption.allCases) { fc in
                                Text(fc.rawValue).tag(fc)
                            }
                        }
                        .labelsHidden()
                        .disabled(!isConnected)
                    }
                }

                Divider()

                // Modem Output Controls & Input Indicators
                HStack(spacing: 12) {
                    Toggle("DTR", isOn: Binding(
                        get: { port.dtr },
                        set: { viewModel.setDTR($0, portIndex: port.id) }
                    ))
                    .toggleStyle(.button)
                    .controlSize(.small)
                    .disabled(!isConnected)

                    Toggle("RTS", isOn: Binding(
                        get: { port.rts },
                        set: { viewModel.setRTS($0, portIndex: port.id) }
                    ))
                    .toggleStyle(.button)
                    .controlSize(.small)
                    .disabled(!isConnected)

                    Button("Break") {
                        viewModel.sendBreak(portIndex: port.id)
                    }
                    .controlSize(.small)
                    .disabled(!isConnected)

                    Toggle("Loopback", isOn: Binding(
                        get: { port.loopbackMode },
                        set: { viewModel.setLoopback($0, portIndex: port.id) }
                    ))
                    .toggleStyle(.button)
                    .controlSize(.small)
                    .disabled(!isConnected)

                    Spacer()
                }

                HStack(spacing: 10) {
                    SignalPill(name: "CTS", active: port.cts)
                    SignalPill(name: "DCD", active: port.dcd)
                    SignalPill(name: "DSR", active: port.dsr)
                    SignalPill(name: "RI", active: port.ri)
                    Spacer()
                    Text("TX \(port.txBytes) B  •  RX \(port.rxBytes) B")
                        .font(.caption.monospacedDigit())
                        .foregroundStyle(.secondary)
                }

                HStack {
                    Button {
                        viewModel.runLoopbackTest(portIndex: port.id)
                    } label: {
                        if isTesting {
                            ProgressView()
                                .controlSize(.small)
                        } else {
                            Text("Run Hardware Loopback Test")
                        }
                    }
                    .controlSize(.small)
                    .disabled(!isConnected || isTesting)

                    if let res = loopbackResult {
                        Text(res.passed ? "PASS: \(res.detail)" : "FAIL: \(res.detail)")
                            .font(.caption2)
                            .foregroundStyle(res.passed ? .green : .red)
                            .lineLimit(1)
                    }
                }
            }
            .padding(6)
        }
    }
}

private struct SignalPill: View {
    let name: String
    let active: Bool

    var body: some View {
        HStack(spacing: 4) {
            Circle()
                .fill(active ? Color.green : Color.secondary.opacity(0.3))
                .frame(width: 7, height: 7)
            Text(name)
                .font(.caption2.monospaced())
                .foregroundStyle(active ? .primary : .secondary)
        }
        .padding(.horizontal, 6)
        .padding(.vertical, 2)
        .background(.quaternary.opacity(0.5), in: RoundedRectangle(cornerRadius: 4))
    }
}
