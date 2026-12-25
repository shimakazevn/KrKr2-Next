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
        let version: String
        /// A patch of the user that waits for an answer: it can hold scripts.
        var asks: Bool { there && !agreed && !off && problem.isEmpty }
    }

    struct Status: Decodable {
        let key: String
        let restore: Bool
        let previous: String
        /// A download that did not come up twice and was given up for the one before.
        let gaveup: String
        /// The highest first.
        let layers: [Layer]
    }

    struct Offer: Decodable {
        let status: String
        let version: String
        let size: UInt64
        let url, changelog: String
    }

    private struct Begun: Decodable { let from: UInt64, path: String }
    private struct Finished: Decodable { let error: String }

    enum UpdateError: Error { case http(Int), tooLarge, incomplete, wrong(String), stopped, noPlace }

    static let packaged = "patch3.xp3"

    /// Of the set of patches that the running game has; empty before. For the main thread.
    static var running = ""
    /// How the last look for an update ended: "", "unset", "offline" or what Offer in PatchLayers.h says.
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
        // Downloads and what is chosen lie where the Files app does not show them.
        var own = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appendingPathComponent("patches")
        try? FileManager.default.createDirectory(at: own, withIntermediateDirectories: true)
        var alone = URLResourceValues()
        alone.isExcludedFromBackup = true // they can be fetched again
        try? own.setResourceValues(alone)
        let lines: [String] = [game.folder.path, own.path, caches.path, file?.path ?? "", String(patch?.offset ?? 0), String(patch?.size ?? 0),
                               String(app), Game.documents.path, game.folder.path]
        return ask("open", lines.joined(separator: "\n"))
    }

    static func scan() -> Status? { ask("scan") }
    static func turn(_ kind: String, on: Bool) -> Status? { ask(on ? "on" : "off", kind) }
    static func agree(_ layer: Layer) -> Status? { ask("agree", layer.sha256) }
    static func skip(_ offer: Offer) -> Status? { ask("skip", offer.version) }
    static func restore() -> Status? { ask("restore") }
    /// The game begins to load, or has come up. A new download that never comes up is given up at the next start but one.
    static func starting() { _ = ask("starting", as: Status.self) }
    static func started() { _ = ask("running", as: Status.self) }
    /// Where the manifest is, "" as long as there is no server: PatchConfig.h, for Android alike.
    private static var manifest: String {
        struct Config: Decodable { let manifest: String }
        return ask("config", as: Config.self)?.manifest ?? ""
    }

    /// Lays the patches that count over the game, before it is opened; the folder for what is kept of this set of them.
    static func mount() -> String {
        var out = [CChar](repeating: 0, count: 4096)
        return engine_mount_patches(&out, out.count) == ENGINE_RESULT_OK ? String(cString: out) : ""
    }

    // MARK: Update

    /// The published patch when there is a newer one. Never longer than three seconds, whatever the net does; the game does not wait for it.
    /// The server is only asked whether its answer is another one.
    static func check() async -> Offer? {
        let address = await Task.detached { Self.manifest }.value
        guard let url = URL(string: address), !address.isEmpty else {
            checked = "unset"
            return nil
        }
        let store = UserDefaults.standard
        let kept = store.string(forKey: "patchesAnswer")
        let settings = URLSessionConfiguration.ephemeral
        settings.timeoutIntervalForRequest = 2.5
        settings.timeoutIntervalForResource = 3
        settings.waitsForConnectivity = false
        let session = URLSession(configuration: settings)
        defer { session.finishTasksAndInvalidate() }
        var request = URLRequest(url: url, cachePolicy: .reloadIgnoringLocalCacheData)
        request.setValue("MaitetsuApp", forHTTPHeaderField: "User-Agent")
        if kept != nil, let tag = store.string(forKey: "patchesAnswerTag") { request.setValue(tag, forHTTPHeaderField: "If-None-Match") }
        do {
            let (data, response) = try await session.data(for: request)
            let http = response as? HTTPURLResponse
            let code = http?.statusCode ?? 0
            let text: String
            if code == 304, let kept {
                text = kept
            } else {
                guard code == 200, data.count < 65536 else { throw UpdateError.http(code) }
                text = String(decoding: data, as: UTF8.self)
                store.set(text, forKey: "patchesAnswer")
                store.set(http?.value(forHTTPHeaderField: "ETag"), forKey: "patchesAnswerTag")
            }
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
