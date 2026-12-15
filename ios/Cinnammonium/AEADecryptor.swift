import Foundation
import AppleArchive
import CryptoKit
import System

/// Real Apple Encrypted Archive (.dmg.aea) decryptor using iOS's built-in AppleArchive + CryptoKit HPKE.
/// Ports iDroid's `tools/fwprep/aea/aea.go` (`DecryptFCS` + AEA1 authData parsing) so Apple's
/// `com.apple.wkms.fcs-key-url` (PEM P-256 private key) + `com.apple.wkms.fcs-response`
/// (HPKE DHKEM(P256)/HKDF-SHA256/AES-256-GCM wrapped key) decrypt `.dmg.aea` files straight to disk.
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

    private struct FcsResponse: Decodable {
        let encRequest: String
        let wrappedKey: String

        enum CodingKeys: String, CodingKey {
            case encRequest = "enc-request"
            case wrappedKey = "wrapped-key"
        }
    }

    /// Decrypts `aeaURL` -> `dmgOutURL` using:
    ///   1. User-supplied base64 symmetric key (from Settings)
    ///   2. Embedded `encryption_key` hex metadata
    ///   3. iDroid-style HPKE unwrap (`com.apple.wkms.fcs-key-url` + `com.apple.wkms.fcs-response`)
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

        guard let ctx = ArchiveEncryptionContext(from: readStream) else {
            throw AEAError.openFailed("Not a valid AEA1 archive")
        }

        let metadata = parseAuthData(ctx.authData)

        if let b64 = userKeyBase64?.trimmingCharacters(in: .whitespacesAndNewlines),
           !b64.isEmpty,
           let keyData = Data(base64Encoded: b64) {
            try ctx.setSymmetricKey(SymmetricKey(data: keyData))
        } else if let hexKeyData = metadata["encryption_key"],
                  let hexStr = String(data: hexKeyData, encoding: .utf8),
                  let rawSym = dataFromHex(hexStr) {
            try ctx.setSymmetricKey(SymmetricKey(data: rawSym))
        } else if let keyUrlData = metadata["com.apple.wkms.fcs-key-url"],
                  let keyUrlStr = String(data: keyUrlData, encoding: .utf8),
                  let keyURL = URL(string: keyUrlStr),
                  let fcsRespData = metadata["com.apple.wkms.fcs-response"] {
            progress?("Fetching Apple FCS P-256 key & unwrapping via HPKE...", 0.35)
            let symKey = try await unwrapFcsKey(keyURL: keyURL, fcsResponseData: fcsRespData)
            try ctx.setSymmetricKey(SymmetricKey(data: symKey))
        } else {
            throw AEAError.missingKey("No fcs-key-url/fcs-response in AEA metadata. Enter AEA key in Settings.")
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

    /// Ports iDroid's `Metadata.DecryptFCS` (HPKE DHKEM(P256), HKDF-SHA256, AES-256-GCM).
    private static func unwrapFcsKey(keyURL: URL, fcsResponseData: Data) async throws -> Data {
        let fcsResp = try JSONDecoder().decode(FcsResponse.self, from: fcsResponseData)
        guard let encRequest = Data(base64Encoded: fcsResp.encRequest),
              let wrappedKey = Data(base64Encoded: fcsResp.wrappedKey) else {
            throw AEAError.decryptFailed("Invalid base64 in com.apple.wkms.fcs-response")
        }

        let (pemData, resp) = try await URLSession.shared.data(from: keyURL)
        if let http = resp as? HTTPURLResponse, http.statusCode != 200 {
            throw AEAError.missingKey("Apple key server returned HTTP \(http.statusCode)")
        }
        guard let pemStr = String(data: pemData, encoding: .utf8) else {
            throw AEAError.decryptFailed("Invalid PEM key encoding")
        }

        let privKey = try P256.KeyAgreement.PrivateKey(pemRepresentation: pemStr)
        let suite = HPKE.Ciphersuite.P256_SHA256_AES_GCM_256
        var recipient = try HPKE.Recipient(
            privateKey: privKey,
            ciphersuite: suite,
            info: Data(),
            encapsulatedKey: encRequest
        )
        return try recipient.open(wrappedKey)
    }

    /// Parses AEA1 authData: `[uint32_le entryLen][key\0value]` records (with JSON fallback).
    private static func parseAuthData(_ data: Data?) -> [String: Data] {
        var result: [String: Data] = [:]
        guard let data = data, !data.isEmpty else { return result }

        // 1. Try binary AEA1 authData TLV: [uint32_le total_len][key\0value]...
        var offset = 0
        while offset + 4 <= data.count {
            let len = data.withUnsafeBytes { raw -> UInt32 in
                raw.loadUnaligned(fromByteOffset: offset, as: UInt32.self).littleEndian
            }
            if len < 4 || offset + Int(len) > data.count { break }
            let entry = data.subdata(in: (offset + 4)..<(offset + Int(len)))
            if let nulIdx = entry.firstIndex(of: 0),
               let key = String(data: entry[..<nulIdx], encoding: .utf8) {
                let val = entry[entry.index(after: nulIdx)...]
                result[key] = Data(val)
            }
            offset += Int(len)
        }

        // 2. Fallback: JSON dictionary
        if result.isEmpty,
           let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any] {
            for (k, v) in json {
                if let s = v as? String, let d = s.data(using: .utf8) {
                    result[k] = d
                } else if let obj = try? JSONSerialization.data(withJSONObject: v) {
                    result[k] = obj
                }
            }
        }
        return result
    }

    private static func dataFromHex(_ hex: String) -> Data? {
        let clean = hex.trimmingCharacters(in: .whitespacesAndNewlines)
        guard clean.count % 2 == 0 else { return nil }
        var out = Data(capacity: clean.count / 2)
        var idx = clean.startIndex
        while idx < clean.endIndex {
            let next = clean.index(idx, offsetBy: 2)
            guard let byte = UInt8(clean[idx..<next], radix: 16) else { return nil }
            out.append(byte)
            idx = next
        }
        return out
    }
}
