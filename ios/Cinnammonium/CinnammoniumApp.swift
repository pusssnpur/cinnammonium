import SwiftUI
import UniformTypeIdentifiers

@main
struct CinnammoniumApp: App {
    var body: some Scene {
        WindowGroup {
            DeviceFamilyPickerView()
        }
    }
}

// MARK: - Step 1: Select Apple Device Family (Watch, iPhone, iPad, Mac)

struct DeviceFamilyPickerView: View {
    @StateObject private var downloader = IPSWDownloader()

    var body: some View {
        NavigationStack {
            List {
                Section("Choose Apple Device") {
                    ForEach(AppleDeviceFamily.allCases) { family in
                        NavigationLink {
                            ModelPickerView(family: family, downloader: downloader)
                        } label: {
                            HStack(spacing: 14) {
                                Image(systemName: family.systemImage)
                                    .font(.title2)
                                    .foregroundStyle(.orange)
                                    .frame(width: 32)
                                VStack(alignment: .leading, spacing: 2) {
                                    Text(family.rawValue)
                                        .font(.headline)
                                    Text("\(family.osName) • \(family.models.count) Apple Silicon / arm64 models")
                                        .font(.caption)
                                        .foregroundStyle(.secondary)
                                }
                            }
                            .padding(.vertical, 4)
                        }
                    }
                }
            }
            .navigationTitle("Cinnammonium")
        }
    }
}

// MARK: - Step 2: Select Model

struct ModelPickerView: View {
    let family: AppleDeviceFamily
    @ObservedObject var downloader: IPSWDownloader

    var body: some View {
        List {
            Section("\(family.rawValue) Models (\(family.osName))") {
                ForEach(family.models) { model in
                    NavigationLink {
                        FirmwarePickerView(family: family, model: model, downloader: downloader)
                    } label: {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(model.name)
                                .font(.headline)
                            Text("\(model.identifier) • \(model.chip)")
                                .font(.caption)
                                .foregroundStyle(.secondary)
                        }
                    }
                }
            }
        }
        .navigationTitle(family.rawValue)
    }
}

// MARK: - Step 3: Live IPSW List, Streaming Download & Prepare

struct FirmwarePickerView: View {
    let family: AppleDeviceFamily
    let model: AppleDeviceModel
    @ObservedObject var downloader: IPSWDownloader

    @State private var bridge = CinnaEmulatorBridge()
    @State private var showLocalImporter = false
    @State private var isPreparing = false
    @State private var prepareStage = ""
    @State private var prepareProgress: Float = 0
    @State private var activeSessionIpsw: URL?
    @State private var showDisplay = false
    @State private var errorMessage: String?

    var body: some View {
        List {
            if downloader.isDownloading, let active = downloader.activeFirmware {
                Section("Downloading from Apple CDN") {
                    VStack(alignment: .leading, spacing: 8) {
                        Text("\(model.name) — \(family.osName) \(active.version) (\(active.buildid))")
                            .font(.subheadline.bold())
                        ProgressView(value: downloader.downloadProgress)
                        HStack {
                            Text("\(ByteCountFormatter.string(fromByteCount: downloader.bytesWritten, countStyle: .file)) / \(ByteCountFormatter.string(fromByteCount: downloader.totalBytes, countStyle: .file))")
                                .font(.caption)
                                .foregroundStyle(.secondary)
                            Spacer()
                            Button("Cancel", role: .destructive) {
                                downloader.cancelDownload()
                            }
                            .font(.caption)
                        }
                    }
                    .padding(.vertical, 4)
                }
            }

            if isPreparing {
                Section("Preparing Firmware") {
                    VStack(alignment: .leading, spacing: 8) {
                        Text(prepareStage)
                            .font(.subheadline)
                        ProgressView(value: prepareProgress)
                    }
                    .padding(.vertical, 4)
                }
            }

            if let err = errorMessage ?? downloader.downloadError ?? downloader.listError {
                Section {
                    Text(err)
                        .font(.footnote)
                        .foregroundStyle(.red)
                }
            }

            Section("Available \(family.osName) IPSW Builds (ipsw.me)") {
                if downloader.isLoadingList {
                    HStack {
                        ProgressView()
                        Text("Fetching Apple firmware builds for \(model.identifier)...")
                            .font(.subheadline)
                            .foregroundStyle(.secondary)
                    }
                } else {
                    ForEach(downloader.firmwares) { fw in
                        let downloaded = downloader.isDownloaded(fw)
                        Button {
                            downloadAndPrepare(fw)
                        } label: {
                            HStack {
                                VStack(alignment: .leading, spacing: 2) {
                                    HStack(spacing: 6) {
                                        Text("\(family.osName) \(fw.version)")
                                            .font(.headline)
                                        if fw.signed {
                                            Text("Signed")
                                                .font(.caption2.bold())
                                                .padding(.horizontal, 6)
                                                .padding(.vertical, 2)
                                                .background(Color.green.opacity(0.2))
                                                .foregroundStyle(.green)
                                                .clipShape(Capsule())
                                        }
                                    }
                                    Text("Build \(fw.buildid) • \(fw.formattedSize)")
                                        .font(.caption)
                                        .foregroundStyle(.secondary)
                                }
                                Spacer()
                                Image(systemName: downloaded ? "play.circle.fill" : "arrow.down.circle")
                                    .font(.title3)
                                    .foregroundStyle(.orange)
                            }
                        }
                        .disabled(downloader.isDownloading || isPreparing)
                        .tint(.primary)
                    }
                }
            }

            Section("Local Firmware") {
                Button {
                    showLocalImporter = true
                } label: {
                    Label("Import Local .ipsw File", systemImage: "folder")
                }
            }
        }
        .navigationTitle(model.name)
        .task {
            await downloader.fetchFirmwares(for: model)
        }
        .fileImporter(
            isPresented: $showLocalImporter,
            allowedContentTypes: [UTType.zip, UTType.data]
        ) { result in
            if case .success(let url) = result {
                let scoped = url.startAccessingSecurityScopedResource()
                prepareAndLaunch(ipswURL: url, stopScoped: scoped)
            }
        }
        .navigationDestination(isPresented: $showDisplay) {
            LiveEmulatorDisplayView(family: family, model: model, bridge: bridge)
        }
    }

    private func downloadAndPrepare(_ fw: IpswFirmware) {
        errorMessage = nil
        downloader.startDownload(fw) { result in
            switch result {
            case .success(let fileURL):
                prepareAndLaunch(ipswURL: fileURL, stopScoped: false)
            case .failure(let err):
                errorMessage = "Download failed: \(err.localizedDescription)"
            }
        }
    }

    private func prepareAndLaunch(ipswURL: URL, stopScoped: Bool) {
        isPreparing = true
        prepareStage = "Inspecting & streaming IPSW..."
        prepareProgress = 0.05
        errorMessage = nil

        let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first!
        let workDir = docs.appendingPathComponent("boot/\(model.identifier)").path

        DispatchQueue.global(qos: .userInitiated).async {
            defer { if stopScoped { ipswURL.stopAccessingSecurityScopedResource() } }
            do {
                try bridge.bootWatchIpsw(
                    ipswURL.path,
                    workDir: workDir,
                    metalLayer: nil,
                    progress: { stage, p in
                        self.prepareStage = stage
                        self.prepareProgress = p
                    }
                )
                DispatchQueue.main.async {
                    self.isPreparing = false
                    self.activeSessionIpsw = ipswURL
                    self.showDisplay = true
                }
            } catch {
                DispatchQueue.main.async {
                    self.isPreparing = false
                    self.errorMessage = "Prepare failed: \(error.localizedDescription)"
                }
            }
        }
    }
}

// MARK: - Step 4: Live Metal Display & Hardware Controls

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

struct LiveEmulatorDisplayView: View {
    let family: AppleDeviceFamily
    let model: AppleDeviceModel
    let bridge: CinnaEmulatorBridge

    @State private var isOnWrist = true
    @State private var metalLayer: CAMetalLayer?

    var body: some View {
        VStack(spacing: 16) {
            if family == .watch {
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
                        bridge.attachMetalLayer(layer)
                    }
                        .frame(width: 210, height: 256)
                        .clipShape(RoundedRectangle(cornerRadius: 36, style: .continuous))
                        .gesture(
                            DragGesture(minimumDistance: 0)
                                .onChanged { v in
                                    bridge.sendTouchX(Float(max(0, min(1, v.location.x / 210))),
                                                      y: Float(max(0, min(1, v.location.y / 256))),
                                                      pressure: 0.5, phase: 1)
                                }
                                .onEnded { v in
                                    bridge.sendTouchX(Float(max(0, min(1, v.location.x / 210))),
                                                      y: Float(max(0, min(1, v.location.y / 256))),
                                                      pressure: 0.0, phase: 2)
                                }
                        )
                }

                HStack(spacing: 12) {
                    Button("Crown ↑") { bridge.sendDigitalCrownScroll(1.0) }.buttonStyle(.bordered)
                    Button("Crown ↓") { bridge.sendDigitalCrownScroll(-1.0) }.buttonStyle(.bordered)
                    Button("Crown") {
                        bridge.sendCrownButton(true)
                        DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) { bridge.sendCrownButton(false) }
                    }.buttonStyle(.bordered)
                    Button("Side") {
                        bridge.sendSideButton(true)
                        DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) { bridge.sendSideButton(false) }
                    }.buttonStyle(.bordered)
                }
                .font(.caption)

                Toggle("Wrist Detected (Unlock Carousel)", isOn: $isOnWrist)
                    .onChange(of: isOnWrist) { _, newVal in bridge.setWristDetected(newVal) }
                    .padding(.horizontal)
            } else {
                MetalDisplayView { layer in
                    self.metalLayer = layer
                    bridge.attachMetalLayer(layer)
                }
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                    .clipShape(RoundedRectangle(cornerRadius: 16))
                    .padding()
            }

            Text("\(model.name) (\(family.osName)) — Running with JIT & Metal")
                .font(.footnote)
                .foregroundStyle(.secondary)
        }
        .navigationTitle(model.name)
        .navigationBarTitleDisplayMode(.inline)
        .onDisappear {
            bridge.stop()
        }
    }
}
