import CryptoKit
import Foundation

/// Keeps patch3.xp3, the translation, up to date. mobile/asset_pack/release_patch.py
/// makes the files: every patch ends with a stamp holding its version and size, so a
/// patch is recognised wherever it comes from, and one that was cut off is not.
/// The same rules as PatchUpdater.kt.
final class PatchUpdater: NSObject, URLSessionDataDelegate {
    struct Release: Decodable {
        let version: Int
        let file: String
        let size: UInt64
        let sha256: String
    }

    enum UpdateError: Error { case http(Int), tooLarge, incomplete, damaged, stopped }

    static let name = "patch3.xp3"
    private static let address = "https://github.com/shimakazevn/maitetsu-mobile-update/releases/download/mobile-patch/"
    private static let stamp: UInt64 = 24
    private static let maxSize: UInt64 = 1 << 30

    private let packaged: Game.Slice?
    private let installed: URL
    private let partial: URL
    private let marker: URL
    private let files = FileManager.default

    init(game: Game) {
        packaged = game.archives[Self.name]
        installed = game.folder.appendingPathComponent(Self.name)
        partial = game.folder.appendingPathComponent(Self.name + ".part")
        marker = game.folder.appendingPathComponent(Self.name + ".part.sha256")
    }

    // MARK: Versions

    /// "MTSUPAT1", u32 version, u32 zero, u64 size with the stamp; 0 without a valid one.
    private static func version(of slice: Game.Slice) -> Int {
        guard slice.size >= stamp, let handle = try? FileHandle(forReadingFrom: slice.file) else { return 0 }
        defer { try? handle.close() }
        guard (try? handle.seek(toOffset: slice.offset + slice.size - stamp)) != nil,
              let end = try? handle.read(upToCount: Int(stamp)), end.count == Int(stamp),
              end.prefix(8) == Data("MTSUPAT1".utf8), end.little(at: 16, bytes: 8) == slice.size else { return 0 }
        return Int(end.little(at: 8, bytes: 4))
    }

    private static func size(of file: URL) -> UInt64? {
        (try? FileManager.default.attributesOfItem(atPath: file.path))?[.size] as? UInt64
    }

    private static func version(of file: URL) -> Int {
        size(of: file).map { version(of: Game.Slice(file: file, offset: 0, size: $0)) } ?? 0
    }

    /// The version the game would use now; 0 when it is unknown.
    private var current: Int {
        files.fileExists(atPath: installed.path) ? Self.version(of: installed) : packaged.map(Self.version(of:)) ?? 0
    }

    /// Installs a newer patch that was put into the documents by hand, and drops an
    /// installed one that the game data has overtaken. A patch without a stamp was
    /// put into the game folder on purpose and stays.
    func settle() {
        let inPackage = packaged.map(Self.version(of:)) ?? 0
        let own = files.fileExists(atPath: installed.path) ? Self.version(of: installed) : 0
        let all = (try? files.contentsOfDirectory(at: Game.documents, includingPropertiesForKeys: nil)) ?? []
        let found = all.filter {
            $0.lastPathComponent.range(of: #"^patch3([ _(-].*)?\.xp3$"#, options: [.regularExpression, .caseInsensitive]) != nil
        }.map { ($0, Self.version(of: $0)) }.max { $0.1 < $1.1 }
        if let found, found.1 > max(inPackage, own) {
            Log.write("installing patch \(found.1) from \(found.0.lastPathComponent)")
            try? install(found.0)
        } else if own > 0, own < inPackage {
            Log.write("patch \(own) is older than the packaged \(inPackage)")
            try? files.removeItem(at: installed)
        }
    }

    private func install(_ file: URL) throws {
        if files.fileExists(atPath: installed.path) {
            _ = try files.replaceItemAt(installed, withItemAt: file)
        } else {
            try files.moveItem(at: file, to: installed)
        }
    }

    // MARK: Update

    /// The published patch when it is newer than the current one.
    func findUpdate() async -> Release? {
        var request = URLRequest(url: URL(string: Self.address + "patch3.json")!,
                                 cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 6)
        request.setValue("MaitetsuApp", forHTTPHeaderField: "User-Agent")
        do {
            let (data, response) = try await URLSession.shared.data(for: request)
            let code = (response as? HTTPURLResponse)?.statusCode ?? 0
            guard code == 200 else { throw UpdateError.http(code) }
            let release = try JSONDecoder().decode(Release.self, from: data)
            guard release.file.range(of: #"^patch3_\d+\.xp3$"#, options: .regularExpression) != nil,
                  (Self.stamp...Self.maxSize).contains(release.size) else { throw UpdateError.damaged }
            return release.version > current ? release : nil
        } catch {
            Log.write("no update check: \(error)")
            return nil
        }
    }

    private var output: FileHandle?
    private var received: UInt64 = 0
    private var expected: UInt64 = 0
    private var failure: Error?
    private var progress: ((Double) -> Void)?
    private var finished: CheckedContinuation<Void, Error>?
    private var task: URLSessionDataTask?

    func stop() { task?.cancel() }

    /// Downloads and installs a release, going on with a download that was broken off.
    /// The old patch stays in use until the new one is complete and verified.
    func download(_ release: Release, progress: @escaping (Double) -> Void) async throws {
        let sum = release.sha256.lowercased()
        if (try? String(contentsOf: marker, encoding: .utf8)) != sum || (Self.size(of: partial) ?? 0) > release.size {
            try? files.removeItem(at: partial)
        }
        try sum.write(to: marker, atomically: true, encoding: .utf8)
        if !files.fileExists(atPath: partial.path) { files.createFile(atPath: partial.path, contents: nil) }

        received = Self.size(of: partial) ?? 0
        expected = release.size
        if received < expected {
            self.progress = progress
            failure = nil
            let handle = try FileHandle(forWritingTo: partial)
            try handle.seekToEnd()
            output = handle
            defer {
                try? handle.close()
                output = nil
            }
            var request = URLRequest(url: URL(string: Self.address + release.file)!,
                                     cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 20)
            request.setValue("MaitetsuApp", forHTTPHeaderField: "User-Agent")
            request.setValue("identity", forHTTPHeaderField: "Accept-Encoding")
            if received > 0 { request.setValue("bytes=\(received)-", forHTTPHeaderField: "Range") }
            let session = URLSession(configuration: .ephemeral, delegate: self, delegateQueue: nil)
            defer { session.finishTasksAndInvalidate() }
            try await withCheckedThrowingContinuation { (c: CheckedContinuation<Void, Error>) in
                finished = c
                task = session.dataTask(with: request)
                task?.resume()
            }
        }
        guard received == expected else { throw UpdateError.incomplete }
        guard try Self.sha256(partial) == sum, Self.version(of: partial) == release.version else {
            try? files.removeItem(at: partial)
            throw UpdateError.damaged
        }
        try install(partial)
        try? files.removeItem(at: marker)
    }

    func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive response: URLResponse,
                    completionHandler: @escaping (URLSession.ResponseDisposition) -> Void) {
        let code = (response as? HTTPURLResponse)?.statusCode ?? 0
        if code == 200 {    // the server sends all of it
            try? output?.truncate(atOffset: 0)
            received = 0
        } else if code != 206 {
            failure = UpdateError.http(code)
            return completionHandler(.cancel)
        }
        completionHandler(.allow)
    }

    func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive data: Data) {
        guard failure == nil else { return }
        do {
            guard received + UInt64(data.count) <= expected else { throw UpdateError.tooLarge }
            try output?.write(contentsOf: data)
            received += UInt64(data.count)
            progress?(Double(received) / Double(expected))
        } catch {
            failure = error
            dataTask.cancel()
        }
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
        let stopped = (error as? URLError)?.code == .cancelled
        if let error = failure ?? (stopped ? UpdateError.stopped : error) {
            finished?.resume(throwing: error)
        } else {
            finished?.resume()
        }
        finished = nil
    }

    private static func sha256(_ file: URL) throws -> String {
        let handle = try FileHandle(forReadingFrom: file)
        defer { try? handle.close() }
        var hash = SHA256()
        while let part = try handle.read(upToCount: 1 << 20), !part.isEmpty { hash.update(data: part) }
        return hash.finalize().map { String(format: "%02x", $0) }.joined()
    }
}
