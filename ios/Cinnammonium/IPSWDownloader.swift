import Foundation
import Combine

enum AppleDeviceFamily: String, CaseIterable, Identifiable {
    case watch  = "Apple Watch"
    case iphone = "iPhone"
    case ipad   = "iPad"
    case mac    = "Mac"

    var id: String { rawValue }

    var osName: String {
        switch self {
        case .watch:  return "watchOS"
        case .iphone: return "iOS"
        case .ipad:   return "iPadOS"
        case .mac:    return "macOS"
        }
    }

    var systemImage: String {
        switch self {
        case .watch:  return "applewatch"
        case .iphone: return "iphone"
        case .ipad:   return "ipad"
        case .mac:    return "laptopcomputer"
        }
    }

    var models: [AppleDeviceModel] {
        switch self {
        case .watch:
            return [
                AppleDeviceModel(name: "Apple Watch Series 9 (41mm)", identifier: "Watch7,1", chip: "S9 (arm64e)"),
                AppleDeviceModel(name: "Apple Watch Series 9 (45mm)", identifier: "Watch7,2", chip: "S9 (arm64e)"),
                AppleDeviceModel(name: "Apple Watch Ultra 2",         identifier: "Watch7,5", chip: "S9 (arm64e)"),
                AppleDeviceModel(name: "Apple Watch Series 10 (42mm)", identifier: "Watch7,8", chip: "S10 (arm64e)"),
                AppleDeviceModel(name: "Apple Watch Series 10 (46mm)", identifier: "Watch7,9", chip: "S10 (arm64e)"),
            ]
        case .iphone:
            return [
                AppleDeviceModel(name: "iPhone 14",      identifier: "iPhone14,7", chip: "A15 (arm64e)"),
                AppleDeviceModel(name: "iPhone 15 Pro",  identifier: "iPhone16,1", chip: "A17 Pro (arm64e)"),
                AppleDeviceModel(name: "iPhone 16 Pro",  identifier: "iPhone17,1", chip: "A18 Pro (arm64e)"),
            ]
        case .ipad:
            return [
                AppleDeviceModel(name: "iPad mini (6th gen)", identifier: "iPad14,1", chip: "A15 (arm64e)"),
                AppleDeviceModel(name: "iPad Air (M2)",       identifier: "iPad14,8", chip: "M2 (arm64e)"),
                AppleDeviceModel(name: "iPad Pro 11\" (M4)",  identifier: "iPad16,3", chip: "M4 (arm64e)"),
            ]
        case .mac:
            return [
                AppleDeviceModel(name: "MacBook Air (M1)",      identifier: "MacBookAir10,1", chip: "M1 (arm64e)"),
                AppleDeviceModel(name: "MacBook Air (M2)",      identifier: "Mac14,2",        chip: "M2 (arm64e)"),
                AppleDeviceModel(name: "MacBook Pro 14\" (M3)", identifier: "Mac15,3",        chip: "M3 (arm64e)"),
                AppleDeviceModel(name: "Apple Virtual Mac",     identifier: "VirtualMac2,1",  chip: "vmapple (arm64)"),
            ]
        }
    }
}

struct AppleDeviceModel: Identifiable, Hashable {
    let name: String
    let identifier: String
    let chip: String
    var id: String { identifier }
}

struct IpswFirmware: Identifiable, Decodable, Hashable {
    let identifier: String
    let version: String
    let buildid: String
    let url: String
    let filesize: Int64
    let signed: Bool

    var id: String { "\(identifier)-\(buildid)" }

    var formattedSize: String {
        ByteCountFormatter.string(fromByteCount: filesize, countStyle: .file)
    }
}

private struct IpswDeviceResponse: Decodable {
    let firmwares: [IpswFirmware]
}

/// Real ipsw.me v4 API client and disk-streaming IPSW downloader.
/// Uses URLSessionDownloadTask so multi-GB Apple IPSWs stream straight to disk (zero RAM spike / Jetsam-safe).
final class IPSWDownloader: NSObject, ObservableObject, URLSessionDownloadDelegate {
    @Published var firmwares: [IpswFirmware] = []
    @Published var isLoadingList = false
    @Published var listError: String?

    @Published var isDownloading = false
    @Published var activeFirmware: IpswFirmware?
    @Published var downloadProgress: Double = 0
    @Published var bytesWritten: Int64 = 0
    @Published var totalBytes: Int64 = 0
    @Published var downloadError: String?

    private var session: URLSession!
    private var activeTask: URLSessionDownloadTask?
    private var completionHandler: ((Result<URL, Error>) -> Void)?

    override init() {
        super.init()
        let config = URLSessionConfiguration.default
        config.waitsForConnectivity = true
        self.session = URLSession(configuration: config, delegate: self, delegateQueue: nil)
    }

    static var ipswDirectory: URL {
        let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first!
        let dir = docs.appendingPathComponent("ipsws", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir
    }

    func localPath(for fw: IpswFirmware) -> URL {
        Self.ipswDirectory.appendingPathComponent("\(fw.identifier)_\(fw.buildid).ipsw")
    }

    func isDownloaded(_ fw: IpswFirmware) -> Bool {
        FileManager.default.fileExists(atPath: localPath(for: fw).path)
    }

    /// Queries https://api.ipsw.me/v4/device/<identifier>?type=ipsw (with OTA fallback for Watch models).
    @MainActor
    func fetchFirmwares(for model: AppleDeviceModel) async {
        isLoadingList = true
        listError = nil
        firmwares = []

        do {
            var list = try await queryApi(identifier: model.identifier, type: "ipsw")
            if list.isEmpty && model.identifier.hasPrefix("Watch") {
                // Some Apple Watch builds are published primarily as OTAs on ipsw.me
                list = try await queryApi(identifier: model.identifier, type: "ota")
            }
            self.firmwares = list
            if list.isEmpty {
                self.listError = "No IPSW/OTA builds returned by ipsw.me for \(model.identifier)."
            }
        } catch {
            self.listError = "Failed to fetch firmware list: \(error.localizedDescription)"
        }
        isLoadingList = false
    }

    private func queryApi(identifier: String, type: String) async throws -> [IpswFirmware] {
        guard let url = URL(string: "https://api.ipsw.me/v4/device/\(identifier)?type=\(type)") else {
            return []
        }
        var req = URLRequest(url: url)
        req.setValue("Cinnammonium/0.1 (iOS)", forHTTPHeaderField: "User-Agent")
        let (data, resp) = try await URLSession.shared.data(for: req)
        if let http = resp as? HTTPURLResponse, http.statusCode != 200 {
            return []
        }
        let decoded = try JSONDecoder().decode(IpswDeviceResponse.self, from: data)
        return decoded.firmwares.filter { !$0.url.isEmpty }
    }

    func startDownload(_ fw: IpswFirmware, completion: @escaping (Result<URL, Error>) -> Void) {
        let dest = localPath(for: fw)
        if FileManager.default.fileExists(atPath: dest.path) {
            completion(.success(dest))
            return
        }
        guard let url = URL(string: fw.url) else {
            completion(.failure(NSError(domain: "IPSWDownloader", code: -1,
                                        userInfo: [NSLocalizedDescriptionKey: "Invalid Apple CDN URL"])))
            return
        }

        DispatchQueue.main.async {
            self.isDownloading = true
            self.activeFirmware = fw
            self.downloadProgress = 0
            self.bytesWritten = 0
            self.totalBytes = fw.filesize
            self.downloadError = nil
        }

        self.completionHandler = completion
        let task = session.downloadTask(with: url)
        self.activeTask = task
        task.resume()
    }

    func cancelDownload() {
        activeTask?.cancel()
        activeTask = nil
        DispatchQueue.main.async {
            self.isDownloading = false
            self.activeFirmware = nil
            self.downloadProgress = 0
        }
    }

    // MARK: - URLSessionDownloadDelegate

    func urlSession(_ session: URLSession,
                    downloadTask: URLSessionDownloadTask,
                    didWriteData bytesWritten: Int64,
                    totalBytesWritten: Int64,
                    totalBytesExpectedToWrite: Int64) {
        let expected = totalBytesExpectedToWrite > 0 ? totalBytesExpectedToWrite : (activeFirmware?.filesize ?? 1)
        let frac = min(1.0, max(0.0, Double(totalBytesWritten) / Double(expected)))
        DispatchQueue.main.async {
            self.bytesWritten = totalBytesWritten
            self.totalBytes = expected
            self.downloadProgress = frac
        }
    }

    func urlSession(_ session: URLSession,
                    downloadTask: URLSessionDownloadTask,
                    didFinishDownloadingTo location: URL) {
        guard let fw = activeFirmware else { return }
        let dest = localPath(for: fw)
        do {
            if FileManager.default.fileExists(atPath: dest.path) {
                try FileManager.default.removeItem(at: dest)
            }
            try FileManager.default.moveItem(at: location, to: dest)
            DispatchQueue.main.async {
                self.isDownloading = false
                self.downloadProgress = 1.0
                self.completionHandler?(.success(dest))
                self.completionHandler = nil
            }
        } catch {
            DispatchQueue.main.async {
                self.isDownloading = false
                self.downloadError = error.localizedDescription
                self.completionHandler?(.failure(error))
                self.completionHandler = nil
            }
        }
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
        guard let error = error else { return }
        DispatchQueue.main.async {
            self.isDownloading = false
            self.downloadError = error.localizedDescription
            self.completionHandler?(.failure(error))
            self.completionHandler = nil
        }
    }
}
