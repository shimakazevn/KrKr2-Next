import AVFoundation
import UIKit

@main
final class AppDelegate: UIResponder, UIApplicationDelegate {
    func application(_ application: UIApplication,
                     didFinishLaunchingWithOptions options: [UIApplication.LaunchOptionsKey: Any]?) -> Bool {
        Log.start()
        Switches.read()
        let session = AVAudioSession.sharedInstance()
        do {
            try session.setCategory(.playback)
            // Music and voices need no quick answer, and the system's audio service
            // works far less with long buffers.
            try session.setPreferredIOBufferDuration(2048.0 / 48000.0)
            try session.setActive(true)
        } catch {
            Log.write("audio session: \(error)")
        }
        application.isIdleTimerDisabled = true
        return true
    }
}

final class SceneDelegate: UIResponder, UIWindowSceneDelegate {
    var window: UIWindow?
    private let game = GameViewController()

    func scene(_ scene: UIScene, willConnectTo session: UISceneSession, options: UIScene.ConnectionOptions) {
        guard let scene = scene as? UIWindowScene else { return }
        let window = UIWindow(windowScene: scene)
        window.rootViewController = game
        window.makeKeyAndVisible()
        self.window = window
        if options.shortcutItem?.type == "patches" { game.showPatches() }
    }

    func windowScene(_ windowScene: UIWindowScene, performActionFor item: UIApplicationShortcutItem, completionHandler: @escaping (Bool) -> Void) {
        if item.type == "patches" { game.showPatches() }
        completionHandler(item.type == "patches")
    }

    func sceneDidBecomeActive(_ scene: UIScene) { game.setActive(true) }
    // iOS ends an app that uses the GPU in the background.
    func sceneWillResignActive(_ scene: UIScene) { game.setActive(false) }
}

/// Everything the engine prints goes to log.txt beside the game, because testers
/// have no other way to see it. The log of the previous run is kept as well.
enum Log {
    static func start() {
        let log = Game.documents.appendingPathComponent("log.txt")
        let old = Game.documents.appendingPathComponent("log_truoc.txt")
        try? FileManager.default.removeItem(at: old)
        try? FileManager.default.moveItem(at: log, to: old)
        freopen(log.path, "a", stdout)
        freopen(log.path, "a", stderr)
        setvbuf(stdout, nil, _IOLBF, 0)
        setvbuf(stderr, nil, _IONBF, 0)
        let device = UIDevice.current
        write("Maitetsu, \(device.systemName) \(device.systemVersion), \(modelName())")
    }

    static func write(_ text: String) {
        print("[app] \(text)")
    }

    private static func modelName() -> String {
        var info = utsname()
        uname(&info)
        return withUnsafeBytes(of: &info.machine) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) }
    }
}

/// For measuring, what "adb shell setprop debug.krkr2.partial 0" is on Android: lines like KRKR2_partial=0 in
/// switches.txt beside the log. They become environment variables before the engine starts (PerfSwitch.h).
/// The log also says when the device gets warm, because iOS slows it down then.
enum Switches {
    static func read() {
        let file = Game.documents.appendingPathComponent("switches.txt")
        for line in ((try? String(contentsOf: file, encoding: .utf8)) ?? "").split(whereSeparator: \.isNewline) {
            let parts = line.split(separator: "=", maxSplits: 1).map { $0.trimmingCharacters(in: .whitespaces) }
            guard parts.count == 2, parts[0].hasPrefix("KRKR2_") else { continue }
            setenv(parts[0], parts[1], 1)
            Log.write("switch \(parts[0])=\(parts[1])")
        }
        Log.write("thermal state \(ProcessInfo.processInfo.thermalState.rawValue)")
        NotificationCenter.default.addObserver(forName: ProcessInfo.thermalStateDidChangeNotification, object: nil, queue: .main) { _ in
            Log.write("thermal state \(ProcessInfo.processInfo.thermalState.rawValue)")
        }
    }
}

/// Ends the app. exit() would destroy the engine's global objects while its sound
/// threads still use them; that hung the app with the music playing on.
func leave(_ code: Int32) -> Never {
    fflush(nil)
    _exit(code)
}
