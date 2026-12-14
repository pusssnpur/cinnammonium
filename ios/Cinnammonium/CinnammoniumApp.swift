import SwiftUI
import UniformTypeIdentifiers

@main
struct CinnammoniumApp: App {
    var body: some Scene {
        WindowGroup {
            WatchHostView()
        }
    }
}

struct MetalDisplayView: UIViewRepresentable {
    var onLayerReady: (CAMetalLayer) -> Void

    final class MetalHostUIView: UIView {
        override class var layerClass: AnyClass { CAMetalLayer.self }
        var metalLayer: CAMetalLayer { layer as! CAMetalLayer }
    }

    func makeUIView(context: Context) -> MetalHostUIView {
        let v = MetalHostUIView()
        v.backgroundColor = .black
        v.metalLayer.contentsScale = UIScreen.main.scale
        onLayerReady(v.metalLayer)
        return v
    }

    func updateUIView(_ uiView: MetalHostUIView, context: Context) {}
}

struct WatchHostView: View {
    @State private var bridge = CinnaEmulatorBridge()
    @State private var metalLayer: CAMetalLayer?
    @State private var showIpswPicker = false
    @State private var statusText = "Import a watchOS arm64 IPSW (Series 9 / Ultra 2+) to boot Carousel"
    @State private var progress: Float = 0.0
    @State private var isOnWrist = true

    var body: some View {
        NavigationStack {
            VStack(spacing: 16) {
                // Apple Watch Case + Live Carousel CAMetalLayer
                ZStack {
                    RoundedRectangle(cornerRadius: 46, style: .continuous)
                        .fill(Color(white: 0.12))
                        .frame(width: 240, height: 290)
                        .overlay(
                            RoundedRectangle(cornerRadius: 46, style: .continuous)
                                .stroke(Color.gray.opacity(0.4), lineWidth: 3)
                        )

                    MetalDisplayView { layer in
                        self.metalLayer = layer
                    }
                    .frame(width: 210, height: 256)
                    .clipShape(RoundedRectangle(cornerRadius: 36, style: .continuous))
                    .gesture(
                        DragGesture(minimumDistance: 0)
                            .onChanged { value in
                                let nx = Float(max(0, min(1, value.location.x / 210.0)))
                                let ny = Float(max(0, min(1, value.location.y / 256.0)))
                                bridge.sendTouchX(nx, y: ny, pressure: 0.5, phase: 1)
                            }
                            .onEnded { value in
                                let nx = Float(max(0, min(1, value.location.x / 210.0)))
                                let ny = Float(max(0, min(1, value.location.y / 256.0)))
                                bridge.sendTouchX(nx, y: ny, pressure: 0.0, phase: 2)
                            }
                    )
                }

                // Virtualized Watch Hardware Controls (Digital Crown, Side/Action Buttons, Wrist Detect)
                HStack(spacing: 12) {
                    Button("Crown ↑") { bridge.sendDigitalCrownScroll(1.0) }
                        .buttonStyle(.bordered)
                    Button("Crown ↓") { bridge.sendDigitalCrownScroll(-1.0) }
                        .buttonStyle(.bordered)
                    Button("Crown Press") {
                        bridge.sendCrownButton(true)
                        DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) {
                            bridge.sendCrownButton(false)
                        }
                    }
                    .buttonStyle(.bordered)
                    Button("Side") {
                        bridge.sendSideButton(true)
                        DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) {
                            bridge.sendSideButton(false)
                        }
                    }
                    .buttonStyle(.bordered)
                }
                .font(.caption)

                Toggle("Wrist Detected (Unlock Carousel)", isOn: $isOnWrist)
                    .onChange(of: isOnWrist) { _, newVal in
                        bridge.setWristDetected(newVal)
                    }
                    .padding(.horizontal)

                if progress > 0 && progress < 1 {
                    ProgressView(value: progress)
                        .padding(.horizontal)
                }

                Text(statusText)
                    .font(.footnote)
                    .foregroundStyle(.secondary)
                    .multilineTextAlignment(.center)
                    .padding(.horizontal)

                Button("Select & Boot watchOS IPSW") {
                    showIpswPicker = true
                }
                .buttonStyle(.borderedProminent)
                .tint(.orange)
            }
            .padding()
            .navigationTitle("Cinnammonium")
            .fileImporter(
                isPresented: $showIpswPicker,
                allowedContentTypes: [UTType.zip, UTType.data]
            ) { result in
                switch result {
                case .success(let url):
                    let scoped = url.startAccessingSecurityScopedResource()
                    let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first!
                    let workDir = docs.appendingPathComponent("watchos_boot").path
                    DispatchQueue.global(qos: .userInitiated).async {
                        defer { if scoped { url.stopAccessingSecurityScopedResource() } }
                        do {
                            try bridge.bootWatchIpsw(
                                url.path,
                                workDir: workDir,
                                metalLayer: metalLayer,
                                progress: { stage, p in
                                    self.statusText = stage
                                    self.progress = p
                                }
                            )
                            DispatchQueue.main.async {
                                self.statusText = "watchOS booted into Carousel (NanoRegistry paired)"
                                self.progress = 1.0
                            }
                        } catch {
                            DispatchQueue.main.async {
                                self.statusText = "Boot failed: \(error.localizedDescription)"
                            }
                        }
                    }
                case .failure(let err):
                    statusText = "Picker error: \(err.localizedDescription)"
                }
            }
        }
    }
}
