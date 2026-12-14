import Foundation
import AppleArchive
import System

/// Real Apple Encrypted Archive (.dmg.aea) decryptor using iOS's built-in AppleArchive.framework.
/// Streams multi-GB .dmg.aea files to .dmg on disk without loading them into RAM (Jetsam-safe).
enum AEADecryptor {

    enum AEAError: LocalizedError {
        case openFailed(String)
        case missingKey(String)
        case decryptFailed(String)

        var errorDescription: String? {
            switch self {
            case .openFailed(let m): return "AEA open failed: \(m)"
            case .missingKey(let m): return "AEA key required: \(m)"
            case .decryptFailed(let m): return "AEA decryption failed: \(m)"
            }
        }
    }

    /// Decrypts `aeaURL` -> `dmgOutURL` using either a user-supplied base64 symmetric key
    /// or by fetching Apple's public FCS key from `com.apple.wkms.fcs-key-url` in the AEA authData.
    static func decrypt(aeaURL: URL,
                        to dmgOutURL: URL,
                        userKeyBase64: String? = nil,
                        progress: ((String, Float) -> Void)? = nil) async throws {
        progress?("Opening Apple Encrypted Archive (.dmg.aea)...", 0.25)

        guard let readStream = ArchiveByteStream.fileStream(
            path: FilePath(aeaURL.path),
            mode: .readOnly,
            options: [],
            permissions: []
        ) else {
            throw AEAError.openFailed(aeaURL.lastPathComponent)
        }
        defer { try? readStream.close() }

        guard let ctx = AEAContext(encryptedArchive: readStream) else {
            throw AEAError.openFailed("Not a valid AEA1 archive")
        }

        // 1. Try user-provided base64 symmetric key if present
        if let b64 = userKeyBase64?.trimmingCharacters(in: .whitespacesAndNewlines),
           !b64.isEmpty,
           let keyData = Data(base64Encoded: b64) {
            try ctx.setSymmetricKey(keyData)
        } else if let keyURL = extractFcsKeyURL(from: ctx.authData) {
            // 2. Fetch Apple's FCS key from com.apple.wkms.fcs-key-url
            progress?("Fetching Apple FCS decryption key...", 0.35)
            let (keyData, resp) = try await URLSession.shared.data(from: keyURL)
            if let http = resp as? HTTPURLResponse, http.statusCode == 200, !keyData.isEmpty {
                if let rawKey = parseFcsKeyPayload(keyData) {
                    try ctx.setSymmetricKey(rawKey)
                } else {
                    try ctx.setSymmetricKey(keyData)
                }
            } else {
                throw AEAError.missingKey("Apple key server returned HTTP \((resp as? HTTPURLResponse)?.statusCode ?? 0). Enter AEA key in Settings.")
            }
        } else {
            throw AEAError.missingKey("No fcs-key-url in AEA authData. Enter AEA key in Settings.")
        }

        progress?("Decrypting .dmg.aea to disk...", 0.50)

        guard let decStream = ArchiveByteStream.decryptionStream(
            readingFrom: readStream,
            encryptionContext: ctx
        ) else {
            throw AEAError.decryptFailed("Could not create AEA decryption stream (bad key?)")
        }
        defer { try? decStream.close() }

        guard let outStream = ArchiveByteStream.fileStream(
            path: FilePath(dmgOutURL.path),
            mode: .writeOnly,
            options: [.create, .truncate],
            permissions: FilePermissions(rawValue: 0o644)
        ) else {
            throw AEAError.decryptFailed("Cannot create output DMG at \(dmgOutURL.path)")
        }
        defer { try? outStream.close() }

        _ = try ArchiveByteStream.process(readingFrom: decStream, writingTo: outStream)
        progress?("Decrypted rootfs DMG ready", 0.70)
    }

    private static func extractFcsKeyURL(from authData: Data?) -> URL? {
        guard let authData = authData, !authData.isEmpty else { return nil }
        if let json = try? JSONSerialization.jsonObject(with: authData) as? [String: Any],
           let urlStr = json["com.apple.wkms.fcs-key-url"] as? String,
           let url = URL(string: urlStr) {
            return url
        }
        if let str = String(data: authData, encoding: .utf8),
           let range = str.range(of: "https://") {
            let tail = String(str[range.lowerBound...])
            let end = tail.firstIndex(where: { $0 == "\"" || $0 == "\0" || $0.isWhitespace }) ?? tail.endIndex
            return URL(string: String(tail[..<end]))
        }
        return nil
    }

    private static func parseFcsKeyPayload(_ data: Data) -> Data? {
        if let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
           let b64 = (json["key"] as? String) ?? (json["symmetricKey"] as? String),
           let decoded = Data(base64Encoded: b64) {
            return decoded
        }
        return nil
    }
}
