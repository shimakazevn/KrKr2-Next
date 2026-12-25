import Foundation

/// The patches over the game data and the update of the translation. What counts, what is kept and
/// whether a download is right is decided in cpp/core/environ/PatchLayers.h, for Android alike; here
/// is only what fetches. iOS lets no app watch its folders: they are looked at when the app starts,
/// when it comes back, and on the page of patches.
final class Patches: NSObject, URLSessionDataDelegate {
    struct Layer: Decodable {
        let kind, path, sha256, problem: String
        let there, off, agreed, active: Bool
        let size: UInt64
        let version: Int
        /// A patch of the user that waits for an answer: it can hold scripts.
        var asks: Bool { there && !agreed && !off && problem.isEmpty }
    }

    struct Status: Decodable {
        let key: String
        let restore: Bool
        let previous: Int
        /// The highest first.
        let layers: [Layer]
    }

    struct Offer: Decodable {
        let status: String
        let version: Int
        let size: UInt64
        let url, changelog: String
    }

    private struct Begun: Decodable { let from: UInt64, path: String }
    private struct Finished: Decodable { let error: String }

    enum UpdateError: Error { case http(Int), tooLarge, incomplete, wrong(String), stopped, noPlace }

    /// The one address of the manifest; Android has the same in build.gradle.kts.
    static let manifest = "https://github.com/shimakazevn/maitetsu-mobile-update/releases/download/mobile-patch/patch3.json"
    static let packaged = "patch3.xp3"

    /// Of the set of patches that the running game has; empty before. For the main thread.
    static var running = ""
    /// How the last look for an update ended: "", "offer", "none", "skipped", "needsapp", "invalid", "offline".
    static var checked: String {
        get { UserDefaults.standard.string(forKey: "patchesChecked") ?? "" }
        set { UserDefaults.standard.set(newValue, forKey: "patchesChecked") }
    }

    // MARK: The core. May block: not for the main thread.

    private static func ask<T: Decodable>(_ command: String, _ argument: String = "", as type: T.Type = T.self) -> T? {
        var out = [CChar](repeating: 0, count: 1 << 16)
        guard engine_patches(command, argument, &out, out.count) == ENGINE_RESULT_OK else { return nil }
        return try? JSONDecoder().decode(type, from: Data(String(cString: out).utf8))
    }

    static func open(_ game: Game) -> Status? {
        let patch = game.archives[packaged]
        let file = patch?.file ?? game.archives["data.xp3"]?.file
        let caches = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0]
        let app = Int(Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "") ?? 1
        let lines: [String] = [game.folder.path, caches.path, file?.path ?? "", String(patch?.offset ?? 0), String(patch?.size ?? 0),
                               String(app), manifest, Game.documents.path, game.folder.path]
        return ask("open", lines.joined(separator: "\n"))
    }

    static func scan() -> Status? { ask("scan") }
    static func turn(_ kind: String, on: Bool) -> Status? { ask(on ? "on" : "off", kind) }
    static func agree(_ layer: Layer) -> Status? { ask("agree", layer.sha256) }
    static func skip(_ offer: Offer) -> Status? { ask("skip", String(offer.version)) }
    static func restore() -> Status? { ask("restore") }
    /// Takes a newer published patch that the user has put into the documents by hand.
    static func adopt() {
        struct Done: Decodable { let done: Bool }
        _ = ask("adopt", Game.documents.path, as: Done.self)
    }

    /// Lays the patches that count over the game, before it is opened; the folder for what is kept of this set of them.
    static func mount() -> String {
        var out = [CChar](repeating: 0, count: 4096)
        return engine_mount_patches(&out, out.count) == ENGINE_RESULT_OK ? String(cString: out) : ""
    }

    // MARK: Update

    /// The published patch when there is a newer one. Never longer than five seconds, whatever the net does.
    static func check() async -> Offer? {
        let settings = URLSessionConfiguration.ephemeral
        settings.timeoutIntervalForRequest = 4
        settings.timeoutIntervalForResource = 5
        settings.waitsForConnectivity = false
        let session = URLSession(configuration: settings)
        defer { session.finishTasksAndInvalidate() }
        var request = URLRequest(url: URL(string: manifest)!, cachePolicy: .reloadIgnoringLocalCacheData)
        request.setValue("MaitetsuApp", forHTTPHeaderField: "User-Agent")
        do {
            let (data, response) = try await session.data(for: request)
            let code = (response as? HTTPURLResponse)?.statusCode ?? 0
            guard code == 200, data.count < 65536 else { throw UpdateError.http(code) }
            let text = String(decoding: data, as: UTF8.self)
            let offer: Offer? = await Task.detached { Self.ask("offer", text) }.value
            checked = offer?.status ?? "invalid"
            return offer?.status == "offer" ? offer : nil
        } catch {
            Log.write("no update check: \(type(of: error))")
            checked = "offline"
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

    /// Downloads what check() has offered, going on with a download that was broken off. The patch of
    /// before stays in use until the new one is whole and right.
    func download(_ offer: Offer, progress: @escaping (Double) -> Void) async throws {
        guard let address = URL(string: offer.url), address.scheme == "https" else { throw UpdateError.noPlace }
        let begun: Begun? = await Task.detached { Self.ask("begin") }.value
        guard let begun, !begun.path.isEmpty else { throw UpdateError.noPlace }
        received = begun.from
        expected = offer.size
        if received < expected {
            self.progress = progress
            failure = nil
            if !FileManager.default.fileExists(atPath: begun.path) { FileManager.default.createFile(atPath: begun.path, contents: nil) }
            let handle = try FileHandle(forWritingTo: URL(fileURLWithPath: begun.path))
            try handle.seekToEnd()
            output = handle
            defer {
                try? handle.synchronize()
                try? handle.close()
                output = nil
            }
            var request = URLRequest(url: address, cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 20)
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
        let done: Finished? = await Task.detached { Self.ask("finish") }.value
        guard let done, done.error.isEmpty else { throw UpdateError.wrong(done?.error ?? "") }
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse,
                    newRequest request: URLRequest, completionHandler: @escaping (URLRequest?) -> Void) {
        completionHandler(request.url?.scheme == "https" ? request : nil)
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
}
