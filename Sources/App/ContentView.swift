import SwiftUI

struct ContentView: View {
    @State private var viewModel = KeyspanViewModel()

    private static let timeFormatter: DateFormatter = {
        let df = DateFormatter()
        df.dateFormat = "HH:mm:ss.SSS"
        return df
    }()

    var body: some View {
        VStack(spacing: 14) {
            DriverStatusView(viewModel: viewModel)

            HStack(alignment: .top, spacing: 14) {
                ForEach(viewModel.deviceSnapshot.ports) { port in
                    PortCardView(
                        port: port,
                        isConnected: viewModel.deviceSnapshot.phase == .connected,
                        isTesting: viewModel.runningLoopbackPort == port.id,
                        loopbackResult: viewModel.loopbackResults[port.id],
                        viewModel: viewModel
                    )
                }
            }

            GroupBox {
                VStack(alignment: .leading, spacing: 6) {
                    HStack {
                        Text("Diagnostic Log")
                            .font(.caption.weight(.semibold))
                            .foregroundStyle(.secondary)
                        Spacer()
                        Button("Clear") {
                            viewModel.clearLogs()
                        }
                        .controlSize(.mini)
                    }

                    ScrollViewReader { proxy in
                        ScrollView {
                            LazyVStack(alignment: .leading, spacing: 3) {
                                ForEach(viewModel.logs) { entry in
                                    Text("[\(Self.timeFormatter.string(from: entry.timestamp))] \(entry.message)")
                                        .font(.caption.monospaced())
                                        .textSelection(.enabled)
                                        .id(entry.id)
                                }
                            }
                            .frame(maxWidth: .infinity, alignment: .leading)
                        }
                        .frame(minHeight: 110, maxHeight: 160)
                        .onChange(of: viewModel.logs.count) { _, _ in
                            if let last = viewModel.logs.last {
                                proxy.scrollTo(last.id, anchor: .bottom)
                            }
                        }
                    }
                }
                .padding(4)
            }
        }
        .padding(16)
        .frame(minWidth: 820, minHeight: 620)
        .onAppear {
            viewModel.startBridge()
        }
    }
}
