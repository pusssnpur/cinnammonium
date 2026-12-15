import SwiftUI
import UniformTypeIdentifiers

@main
struct CinnammoniumApp: App {
    init() {
        CinnaEmulatorBridge.installJitTrapHandler()
    }

    var body: some Scene {
        WindowGroup {
            MainTabView()
        }
    }
}

struct MainTabView: View {
    @StateObject private var downloader = IPSWDownloader()
    @State private var bridge = CinnaEmulatorBridge()

    var body: some View {
        TabView {
            DeviceFamilyPickerView(downloader: downloader, bridge: bridge)
                .tabItem {
                    Label("Emulate", systemImage: "applewatch")
                }

            DownloadsManagerView()
                .tabItem {
                    Label("Downloads", systemImage: "arrow.down.circle")
                }

            SettingsView(bridge: bridge)
                .tabItem {
                    Label("Settings", systemImage: "gearshape")
                }
        }
        .tint(.orange)
    }
}

// MARK: - Tab 1: Select Apple Device Family (Watch, iPhone, iPad, Mac)

struct DeviceFamilyPickerView: View {
    @ObservedObject var downloader: IPSWDownloader
    let bridge: CinnaEmulatorBridge

    var body: some View {
        NavigationStack {
            List {
                Section("JIT Engine") {
                    HStack {
                        Image(systemName: bridge.isJitAllocated() ? "bolt.fill" : "bolt.slash")
                            .foregroundStyle(bridge.isJitAllocated() ? .green : .orange)
                        Text(bridge.jitStatusSummary())
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                }

                Section("Choose Apple Device") {
                    ForEach(AppleDeviceFamily.allCases) { family in
                        NavigationLink {
                            ModelPickerView(family: family, downloader: downloader, bridge: bridge)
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
    let bridge: CinnaEmulatorBridge

    var body: some View {
        List {
            Section("\(family.rawValue) Models (\(family.osName))") {
                ForEach(family.models) { model in
                    NavigationLink {
                        FirmwarePickerView(family: family, model: model, downloader: downloader, bridge: bridge)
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
    let bridge: CinnaEmulatorBridge

    @State private var showLocalImporter = false
    @State private var isPreparing = false
    @State private var prepareStage = ""
    @State private var prepareProgress: Float = 0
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

            Section("Available \(family.osName) Builds (\(family == .watch ? "AppleDB" : "ipsw.me"))") {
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
                                        if fw.isSigned {
                                            Text("Signed")
                                                .font(.caption2.bold())
                                                .padding(.horizontal, 6)
                                                .padding(.vertical, 2)
                                                .background(Color.green.opacity(0.2))
                                                .foregroundStyle(.green)
                                                .clipShape(Capsule())
                                        }
                                        if let kind = fw.sourceKind {
                                            Text(kind)
                                                .font(.caption2)
                                                .padding(.horizontal, 5)
                                                .padding(.vertical, 2)
                                                .background(Color.orange.opacity(0.15))
                                                .foregroundStyle(.orange)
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
        let workDir = docs.appendingPathComponent("boot/\(model.identifier)")
        let userAeaKey = UserDefaults.standard.string(forKey: "aeaKey")

        Task.detached(priority: .userInitiated) {
            defer { if stopScoped { ipswURL.stopAccessingSecurityScopedResource() } }
            do {
                if family == .mac {
                    await MainActor.run {
                        self.prepareStage = "Fetching Apple AVPBooter ROM..."
                        self.prepareProgress = 0.08
                    }
                    let romURL = try await BootROM.file()
                    await MainActor.run {
                        self.prepareStage = "Prewarming Henge JIT..."
                        self.prepareProgress = 0.12
                    }
                    _ = bridge.prewarmHengeJit(withSizeMB: 256)

                    let fm = FileManager.default
                    let diskPath = workDir.appendingPathComponent("disk.img").path
                    let auxPath = workDir.appendingPathComponent("auxiliary.bin").path
                    if !fm.fileExists(atPath: diskPath) || !fm.fileExists(atPath: auxPath) {
                        await MainActor.run {
                            self.prepareStage = "Installing macOS from IPSW (DFU Restore)..."
                            self.prepareProgress = 0.15
                        }
                        try bridge.installMacOS(
                            fromIpsw: ipswURL.path,
                            romPath: romURL.path,
                            workDir: workDir.path,
                            ramMB: 4096,
                            cpus: 4,
                            progress: { step, p in
                                Task { @MainActor in
                                    self.prepareStage = "macOS Restore Step \(step)..."
                                    self.prepareProgress = Float(0.15 + 0.70 * p)
                                }
                            }
                        )
                    }

                    await MainActor.run {
                        self.prepareStage = "Booting macOS VM..."
                        self.prepareProgress = 0.90
                    }
                    try bridge.bootMacOS(
                        fromWorkDir: workDir.path,
                        romPath: romURL.path,
                        ramMB: 4096,
                        cpus: 4,
                        metalLayer: nil
                    )
                    await MainActor.run {
                        self.prepareStage = "macOS Running"
                        self.prepareProgress = 1.0
                        self.isPreparing = false
                        self.showDisplay = true
                    }
                    return
                }

                try bridge.bootWatchIpsw(
                    ipswURL.path,
                    workDir: workDir.path,
                    metalLayer: nil,
                    progress: { stage, p in
                        Task { @MainActor in
                            self.prepareStage = stage
                            self.prepareProgress = p
                        }
                    }
                )

                // Decrypt .dmg.aea if present, otherwise use unencrypted .dmg directly
                let fm = FileManager.default
                let workItems = (try? fm.contentsOfDirectory(at: workDir, includingPropertiesForKeys: nil)) ?? []
                var dmgToMount: URL? = workItems.first(where: { $0.pathExtension == "dmg" })

                if let aeaFile = workItems.first(where: { $0.pathExtension == "aea" }) {
                    let decDmg = workDir.appendingPathComponent("rootfs_decrypted.dmg")
                    if !fm.fileExists(atPath: decDmg.path) {
                        try await AEADecryptor.decrypt(
                            aeaURL: aeaFile,
                            to: decDmg,
                            userKeyBase64: userAeaKey,
                            progress: { stage, p in
                                Task { @MainActor in
                                    self.prepareStage = stage
                                    self.prepareProgress = p
                                }
                            }
                        )
                    }
                    dmgToMount = decDmg
                }

                let rootfsDir = workDir.appendingPathComponent("rootfs").path
                if let dmg = dmgToMount {
                    await MainActor.run {
                        self.prepareStage = "Extracting APFS/HFS+ rootfs..."
                        self.prepareProgress = 0.85
                    }
                    try bridge.extractDmg(atPath: dmg.path, toRootfs: rootfsDir)
                }

                // Launch ordered iDroid daemon sequence in-process via Henge tl_load + StikJIT
                let daemons = [
                    "\(rootfsDir)/usr/sbin/notifyd",
                    "\(rootfsDir)/usr/sbin/cfprefsd",
                    "\(rootfsDir)/usr/libexec/backboardd",
                    "\(rootfsDir)/System/Library/CoreServices/Carousel.app/Carousel",
                    "\(rootfsDir)/System/Library/CoreServices/SpringBoard.app/SpringBoard",
                    "\(rootfsDir)/System/Library/CoreServices/Finder.app/Contents/MacOS/Finder"
                ]
                var launchedAny = false
                for bin in daemons where fm.fileExists(atPath: bin) {
                    launchedAny = true
                    do {
                        try bridge.launch(inProcessMachO: bin)
                    } catch {
                        await MainActor.run {
                            self.errorMessage = "JIT/Loader: \(error.localizedDescription)"
                        }
                        break
                    }
                }
                if !launchedAny {
                    await MainActor.run {
                        self.errorMessage = "No guest Mach-O binaries found in \(rootfsDir) (check AEA key or DMG)."
                    }
                }

                await MainActor.run {
                    self.isPreparing = false
                    self.showDisplay = true
                }
            } catch {
                await MainActor.run {
                    self.isPreparing = false
                    self.errorMessage = "Prepare failed: \(error.localizedDescription)"
                }
            }
        }
    }
}

// MARK: - Tab 2: Downloaded IPSWs Manager

struct DownloadsManagerView: View {
    @State private var files: [URL] = []

    var body: some View {
        NavigationStack {
            List {
                if files.isEmpty {
                    Text("No IPSWs downloaded yet. Select a device in the Emulate tab to download from Apple CDN.")
                        .font(.footnote)
                        .foregroundStyle(.secondary)
                } else {
                    ForEach(files, id: \.self) { url in
                        let sz = (try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0
                        HStack {
                            VStack(alignment: .leading) {
                                Text(url.lastPathComponent)
                                    .font(.subheadline.bold())
                                Text(ByteCountFormatter.string(fromByteCount: Int64(sz), countStyle: .file))
                                    .font(.caption)
                                    .foregroundStyle(.secondary)
                            }
                            Spacer()
                        }
                    }
                    .onDelete { offsets in
                        for idx in offsets {
                            try? FileManager.default.removeItem(at: files[idx])
                        }
                        files = IPSWDownloader.listDownloadedIpswFiles()
                    }
                }
            }
            .navigationTitle("Downloads")
            .onAppear {
                files = IPSWDownloader.listDownloadedIpswFiles()
            }
        }
    }
}

// MARK: - Tab 3: Settings & JIT Controls

struct SettingsView: View {
    let bridge: CinnaEmulatorBridge

    @AppStorage("jitSizeMB") private var jitSizeMB: Int = 256
    @AppStorage("wxMode") private var wxMode: Int = 0
    @AppStorage("guestRamMB") private var guestRamMB: Int = 2048
    @AppStorage("cpuCores") private var cpuCores: Int = 2
    @AppStorage("wristDetect") private var wristDetect: Bool = true
    @AppStorage("verboseLogging") private var verboseLogging: Bool = false
    @AppStorage("aeaKey") private var aeaKey: String = ""

    @State private var jitStatus: String = ""
    @State private var cacheMessage: String?

    var body: some View {
        NavigationStack {
            Form {
                Section("JIT & W^X Engine") {
                    HStack {
                        Text("Status")
                        Spacer()
                        Text(jitStatus.isEmpty ? bridge.jitStatusSummary() : jitStatus)
                            .font(.caption)
                            .foregroundStyle(bridge.isJitAllocated() ? .green : .secondary)
                    }

                    Picker("W^X Mode", selection: $wxMode) {
                        Text("DualMap (iOS 26+ TXM / StikDebug)").tag(0)
                        Text("Flip (A15+ pre-iOS 26)").tag(1)
                        Text("MAP_JIT (TrollStore / Jailbreak)").tag(2)
                    }

                    Stepper("JIT Pool: \(jitSizeMB) MB", value: $jitSizeMB, in: 64...1024, step: 64)

                    Button("Prewarm / Test JIT Now") {
                        let ok = bridge.prewarmJit(withSizeMB: UInt(jitSizeMB), wxMode: wxMode)
                        jitStatus = ok ? bridge.jitStatusSummary() : "Failed (attach StikDebug / LocalDevVPN first)"
                    }
                }

                Section("Hardware & Memory") {
                    Stepper("Guest RAM: \(guestRamMB) MB", value: $guestRamMB, in: 512...8192, step: 512)
                    Stepper("CPU Cores: \(cpuCores)", value: $cpuCores, in: 1...6)
                    Toggle("Watch Wrist Detection (Unlocked)", isOn: $wristDetect)
                }

                Section("Firmware & Diagnostics") {
                    SecureField("Optional AEA Decryption Key (base64)", text: $aeaKey)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()

                    Toggle("Verbose Kernel & Syscall Logging", isOn: $verboseLogging)
                        .onChange(of: verboseLogging) { _, val in
                            bridge.setVerboseLogging(val)
                        }

                    Button("Run Usermode Guest Self-Test") {
                        cacheMessage = bridge.runGuestSelfTest()
                    }

                    Button("Clear Extracted Rootfs Cache", role: .destructive) {
                        let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first!
                        let bootDir = docs.appendingPathComponent("boot")
                        try? FileManager.default.removeItem(at: bootDir)
                        cacheMessage = "Cleared extracted rootfs cache."
                    }

                    if let msg = cacheMessage {
                        Text(msg)
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                }
            }
            .navigationTitle("Settings")
            .onAppear {
                jitStatus = bridge.jitStatusSummary()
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
    @State private var showConsole = false
    @State private var consoleText = ""

    var body: some View {
        VStack(spacing: 12) {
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
                        bridge.attach(layer)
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
                GeometryReader { geo in
                    MetalDisplayView { layer in
                        self.metalLayer = layer
                        if family == .mac {
                            bridge.attachHengeMetalLayer(layer)
                        } else {
                            bridge.attach(layer)
                        }
                    }
                    .clipShape(RoundedRectangle(cornerRadius: 16))
                    .gesture(
                        DragGesture(minimumDistance: 0)
                            .onChanged { v in
                                if family == .mac, geo.size.width > 0, geo.size.height > 0 {
                                    let nx = max(0.0, min(1.0, Double(v.location.x / geo.size.width)))
                                    let ny = max(0.0, min(1.0, Double(v.location.y / geo.size.height)))
                                    bridge.sendMacPointerAt(x: nx, y: ny)
                                    bridge.sendMacMouseButton(0, down: true)
                                }
                            }
                            .onEnded { _ in
                                if family == .mac {
                                    bridge.sendMacMouseButton(0, down: false)
                                }
                            }
                    )
                }
                .padding(.horizontal)
            }

            HStack {
                Text("\(model.name) (\(family.osName)) — \(bridge.jitStatusSummary())")
                    .font(.caption2)
                    .foregroundStyle(.secondary)
                Spacer()
                Button(showConsole ? "Hide Logs" : "Logs") {
                    consoleText = bridge.recentRuntimeLogs()
                    showConsole.toggle()
                }
                .font(.caption2)
            }
            .padding(.horizontal)

            if showConsole {
                ScrollView {
                    Text(consoleText)
                        .font(.system(.caption2, design: .monospaced))
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(8)
                }
                .frame(height: 140)
                .background(Color(white: 0.08))
                .clipShape(RoundedRectangle(cornerRadius: 8))
                .padding(.horizontal)
            }
        }
        .navigationTitle(model.name)
        .navigationBarTitleDisplayMode(.inline)
        .onDisappear {
            bridge.stop()
        }
    }
}
