import AVFoundation
import QuickLook
import UIKit
import UniformTypeIdentifiers

/// ANGLE turns this off so that OpenGL could read the screen back. Nobody does here, and iOS
/// can show frames with less work when they are only drawn to.
final class ScreenLayer: CAMetalLayer {
    override var framebufferOnly: Bool {
        get { super.framebufferOnly }
        set { super.framebufferOnly = true }
    }
}

/// The engine draws into the layer of this view.
final class GameView: UIView {
    override class var layerClass: AnyClass { ScreenLayer.self }

    var onTouch: ((engine_input_event_type_t, Int32, CGPoint, CGPoint, TimeInterval) -> Void)?
    private var pointers: [UITouch: Int32] = [:]

    override init(frame: CGRect) {
        super.init(frame: frame)
        backgroundColor = .black
        isMultipleTouchEnabled = true
        contentScaleFactor = UIScreen.main.nativeScale
        layer.isOpaque = true
    }

    required init?(coder: NSCoder) { fatalError("not used") }

    private func send(_ type: engine_input_event_type_t, _ touches: Set<UITouch>) {
        for touch in touches {
            guard let pointer = pointers[touch] else { continue }
            onTouch?(type, pointer, touch.location(in: self), touch.previousLocation(in: self), touch.timestamp)
        }
    }

    /// Somebody plays already: no time for questions.
    private(set) var touched = false
    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
        touched = true
        for touch in touches {
            pointers[touch] = (0...).first { id in !pointers.values.contains(id) }
        }
        send(ENGINE_INPUT_EVENT_POINTER_DOWN, touches)
    }

    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) {
        send(ENGINE_INPUT_EVENT_POINTER_MOVE, touches)
    }

    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) {
        send(ENGINE_INPUT_EVENT_POINTER_UP, touches)
        touches.forEach { pointers[$0] = nil }
    }

    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) {
        touchesEnded(touches, with: event)
    }
}

/// Opens the game right away and lets the engine draw straight into the window.
final class GameViewController: UIViewController, UIDocumentPickerDelegate, QLPreviewControllerDataSource {
    private enum Phase { case idle, preparing, starting, running, over }

    private let engine = Engine()
    private let gameView = GameView()
    private let spinner = UIActivityIndicatorView(style: .large)
    private let note = UILabel()
    private var link: CADisplayLink?
    private var phase = Phase.idle
    private var active = false
    private let gamepads = Gamepads()
    private var inTick = false
    private var lastFrame: CFTimeInterval = 0

    override var prefersStatusBarHidden: Bool { true }
    override var prefersHomeIndicatorAutoHidden: Bool { true }
    // The game has buttons at the lower edge.
    override var preferredScreenEdgesDeferringSystemGestures: UIRectEdge { .all }
    override var supportedInterfaceOrientations: UIInterfaceOrientationMask { .landscape }

    override func loadView() { view = gameView }

    override func viewDidLoad() {
        super.viewDidLoad()
        gameView.onTouch = { [weak self] type, pointer, at, before, time in
            guard let self, self.phase == .running, self.active else { return }
            let scale = self.gameView.contentScaleFactor
            self.engine.touch(type, pointer: pointer, x: at.x * scale, y: at.y * scale,
                              dx: (at.x - before.x) * scale, dy: (at.y - before.y) * scale, time: time)
        }
        note.textColor = .white
        note.textAlignment = .center
        spinner.color = .white
        let stack = UIStackView(arrangedSubviews: [spinner, note])
        stack.axis = .vertical
        stack.spacing = 12
        stack.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(stack)
        NSLayoutConstraint.activate([stack.centerXAnchor.constraint(equalTo: view.centerXAnchor),
                                     stack.centerYAnchor.constraint(equalTo: view.centerYAnchor)])
        spinner.startAnimating()
    }

    private var pixels: (width: UInt32, height: UInt32) {
        let scale = gameView.contentScaleFactor
        return (UInt32((gameView.bounds.width * scale).rounded()), UInt32((gameView.bounds.height * scale).rounded()))
    }

    override func viewDidLayoutSubviews() {
        super.viewDidLayoutSubviews()
        if phase == .running { engine.resize(width: pixels.width, height: pixels.height) }
    }

    override func viewDidAppear(_ animated: Bool) {
        super.viewDidAppear(animated)
        begin()
    }

    func setActive(_ value: Bool) {
        guard active != value else { return }
        active = value
        if !value { gamepads.release() }
        if phase == .running { value ? engine.resume() : engine.pause() }
        link?.isPaused = !value
        lastFrame = 0
        if value {
            lookForPatches()
            begin()
        }
    }

    // MARK: Start

    /// Looks for the data, also again after the player has copied it.
    private func begin() {
        if wantsPatches { return showPatches() }
        guard phase == .idle, active, view.window != nil, presentedViewController == nil else { return }
        guard let game = Game.find() else { return askForData() }
        phase = .preparing
        Task { @MainActor in
            await settlePatches(game)
            open(game)
        }
    }

    /// Whatever goes wrong here, the game opens.
    private func settlePatches(_ game: Game) async {
        let status = await Task.detached { () -> Patches.Status? in
            Patches.open(game)
        }.value
        // Patches of the user count only after a yes, because they can hold scripts; each file is asked for once.
        for layer in status?.layers ?? [] where layer.asks {
            let yes = await ask(PatchesViewController.question, PatchesViewController.warning(layer), yes: "Dùng", no: "Không dùng")
            _ = await Task.detached { yes ? Patches.agree(layer) : Patches.turn(layer.kind, on: false) }.value
        }
        Patches.running = await Task.detached {
            Patches.starting()
            return Patches.scan()?.key ?? ""
        }.value
    }

    /// Asks the server while the game loads: nothing waits for it. The answer shows only over a title that nobody has touched yet;
    /// whoever plays already is asked at a later start.
    private func lookForUpdate() {
        Task { @MainActor in
            let offer = await Patches.check()
            Log.write("update check: \(Patches.checked)")
            waiting = offer
        }
    }

    /// An update that nobody was asked about yet.
    private var waiting: Patches.Offer?
    private var settled = false
    private var runningSince: CFTimeInterval = 0

    /// With every frame: what waits shows when the title has stood still for a while.
    private func offerAtTitle(_ now: CFTimeInterval) {
        if !settled, now - runningSince > 5 {
            settled = true
            Task.detached { Patches.started() }
        }
        guard let offer = waiting else { return }
        if gameView.touched {
            waiting = nil
        } else if settled, presentedViewController == nil {
            waiting = nil
            Task { @MainActor in await update(offer) }
        }
    }

    private enum Answer { case update, later, skip }

    private func update(_ offer: Patches.Offer) async {
        let megabytes = (offer.size + (1 << 20) - 1) >> 20
        let more = offer.changelog.isEmpty ? "" : "\n\n" + offer.changelog
        var text = "Tải về khoảng \(megabytes) MB. Tiến trình đã lưu không bị ảnh hưởng."
        while true {
            let answer: Answer = await withCheckedContinuation { given in
                let alert = UIAlertController(title: "Có bản dịch mới", message: text + more, preferredStyle: .alert)
                alert.addAction(UIAlertAction(title: "Cập nhật", style: .default) { _ in given.resume(returning: .update) })
                alert.addAction(UIAlertAction(title: "Bỏ qua bản này", style: .default) { _ in given.resume(returning: .skip) })
                alert.addAction(UIAlertAction(title: "Để sau", style: .cancel) { _ in given.resume(returning: .later) })
                present(alert, animated: true)
            }
            if answer == .skip { _ = await Task.detached { Patches.skip(offer) }.value }
            guard answer == .update else { return }
            let patches = Patches()
            let shown = UIAlertController(title: "Đang tải bản dịch…", message: "0%", preferredStyle: .alert)
            shown.addAction(UIAlertAction(title: "Để sau", style: .cancel) { _ in patches.stop() })
            present(shown, animated: true)
            do {
                try await patches.download(offer) { part in
                    DispatchQueue.main.async { shown.message = "\(Int(part * 100))%" }
                }
                await dismissShown()
                toldKey = await Task.detached { Patches.scan()?.key ?? "" }.value
                // An app of iOS cannot start itself again.
                let ready = UIAlertController(title: "Đã tải xong bản dịch \(offer.version)",
                                              message: "Bản mới có hiệu lực khi bạn thoát hẳn game rồi mở lại. Hãy lưu trước nếu bạn đang chơi.", preferredStyle: .alert)
                ready.addAction(UIAlertAction(title: "Đóng", style: .default))
                present(ready, animated: true)
                return
            } catch Patches.UpdateError.stopped {
                return
            } catch {
                Log.write("update failed: \(error)")
                await dismissShown()
                text = "Chưa tải xong. Thử lại sẽ tải tiếp từ chỗ dừng (cả file khoảng \(megabytes) MB)."
            }
        }
    }

    /// The page of patches, over the game or before it.
    func showPatches() {
        guard viewIfLoaded?.window != nil, presentedViewController == nil else { return wantsPatches = true }
        wantsPatches = false
        let page = UINavigationController(rootViewController: PatchesViewController { [weak self] in self?.begin() })
        page.modalPresentationStyle = .fullScreen
        present(page, animated: true)
    }
    private var wantsPatches = false

    /// What lies there now against what the running game has: a new patch counts from the next start.
    private var toldKey = ""
    private func lookForPatches() {
        guard phase == .running else { return }
        Task { @MainActor in
            let key = await Task.detached { Patches.scan()?.key ?? "" }.value
            guard !key.isEmpty, key != Patches.running, key != toldKey, phase == .running, presentedViewController == nil else { return }
            toldKey = key
            let alert = UIAlertController(title: nil, message: "Bản vá đã đổi, sẽ áp dụng khi mở lại game.", preferredStyle: .alert)
            alert.addAction(UIAlertAction(title: "Đóng", style: .default))
            present(alert, animated: true)
        }
    }

    private func dismissShown() async {
        guard presentedViewController != nil else { return }
        await withCheckedContinuation { done in dismiss(animated: true) { done.resume() } }
    }

    private func ask(_ title: String, _ text: String, yes: String, no: String) async -> Bool {
        await withCheckedContinuation { answer in
            let alert = UIAlertController(title: title, message: text, preferredStyle: .alert)
            alert.addAction(UIAlertAction(title: no, style: .cancel) { _ in answer.resume(returning: false) })
            alert.addAction(UIAlertAction(title: yes, style: .default) { _ in answer.resume(returning: true) })
            present(alert, animated: true)
        }
    }

    private func open(_ game: Game) {
        guard engine.open(game, width: pixels.width, height: pixels.height) else { return fail() }
        phase = .starting
        let link = CADisplayLink(target: self, selector: #selector(frame))
        // As fast as the screen goes: 120 with ProMotion (see also Info.plist), else 60.
        // The animations follow the clock, so they only get smoother.
        let fastest = Float(max(UIScreen.main.maximumFramesPerSecond, 60))
        link.preferredFrameRateRange = CAFrameRateRange(minimum: 60, maximum: fastest, preferred: fastest)
        link.isPaused = !active
        link.add(to: .main, forMode: .common)
        self.link = link
        lookForUpdate()
    }

    private func fail() {
        phase = .over
        link?.invalidate()
        spinner.stopAnimating()
        let error = engine.lastError
        Log.write("failed: \(error)")
        let alert = UIAlertController(title: "Không mở được game", message: error, preferredStyle: .alert)
        alert.addAction(UIAlertAction(title: "Đóng", style: .default) { _ in leave(1) })
        present(alert, animated: true)
    }

    // MARK: Frames

    @objc private func frame(_ link: CADisplayLink) {
        // A message box of the engine waits in a nested run loop, which calls this again.
        guard active, !inTick else { return }
        inTick = true
        let now = link.timestamp
        // Not in here: UIKit shows nothing new before this call returns, so a box that the
        // engine opens would stay invisible while the engine waits for its answer.
        RunLoop.main.perform(inModes: [.common]) { [weak self] in
            MainActor.assumeIsolated {
                guard let self else { return }
                self.step(now)
                self.inTick = false
            }
        }
    }

    private func step(_ now: CFTimeInterval) {
        guard active else { return }
        if phase == .starting {
            switch engine.state {
            case .starting: return
            case .failed: return fail()
            case .running:
                guard engine.attach(gameView.layer, width: pixels.width, height: pixels.height) else { return fail() }
                phase = .running
                runningSince = now
                let audio = AVAudioSession.sharedInstance()
                Log.write("audio: \(audio.sampleRate) Hz, buffer \(audio.ioBufferDuration * 1000) ms, options \(audio.categoryOptions.rawValue)")
                spinner.stopAnimating()
                engine.resume()
                GamepadButtons.apply()
            }
        }
        guard phase == .running else { return }
        let delta = lastFrame == 0 ? 16 : (now - lastFrame) * 1000
        lastFrame = now
        gamepads.read(quiet: presentedViewController != nil)
        if !engine.tick(milliseconds: UInt32(min(max(delta, 1), 100))) {
            // The game was closed from its own menu.
            if engine.lastError.contains("terminat") { leave(0) }
            fail()
        } else {
            if engine.takeCloseRequest() { askToClose() }
            if engine.takeGamepadMenu(), presentedViewController == nil { present(UINavigationController(rootViewController: GamepadMenuViewController()), animated: true) }
            if let picture = engine.takeSavedPicture() { tell(picture) }
            offerAtTitle(now)
        }
    }

    // MARK: A picture that the game took of itself

    private var picture: URL?
    private var notice: UIView?

    private func tell(_ file: URL) {
        picture = file
        notice?.removeFromSuperview()
        let label = UILabel()
        label.text = "Đã chụp màn hình, lưu tại \(file.pathComponents.suffix(3).joined(separator: "/"))"
        label.textColor = .white
        label.font = .systemFont(ofSize: 14)
        label.numberOfLines = 2
        label.lineBreakMode = .byTruncatingMiddle
        let open = UIButton(type: .system)
        open.setTitle("Mở", for: .normal)
        open.titleLabel?.font = .boldSystemFont(ofSize: 16)
        open.setContentCompressionResistancePriority(.required, for: .horizontal)
        open.addTarget(self, action: #selector(showPicture), for: .touchUpInside)
        let row = UIStackView(arrangedSubviews: [label, open])
        row.spacing = 20
        row.alignment = .center
        row.isLayoutMarginsRelativeArrangement = true
        row.layoutMargins = UIEdgeInsets(top: 8, left: 18, bottom: 8, right: 18)
        row.backgroundColor = UIColor(white: 0.12, alpha: 0.9)
        row.layer.cornerRadius = 10
        row.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(row)
        NSLayoutConstraint.activate([
            row.centerXAnchor.constraint(equalTo: view.centerXAnchor),
            row.bottomAnchor.constraint(equalTo: view.safeAreaLayoutGuide.bottomAnchor, constant: -48),
            row.widthAnchor.constraint(lessThanOrEqualTo: view.widthAnchor, multiplier: 0.7),
        ])
        notice = row
        DispatchQueue.main.asyncAfter(deadline: .now() + 6) { [weak row] in row?.removeFromSuperview() }
    }

    @objc private func showPicture() {
        notice?.removeFromSuperview()
        guard picture != nil, presentedViewController == nil else { return }
        let preview = QLPreviewController()
        preview.dataSource = self
        present(preview, animated: true)
    }

    func numberOfPreviewItems(in controller: QLPreviewController) -> Int { picture == nil ? 0 : 1 }
    func previewController(_ controller: QLPreviewController, previewItemAt index: Int) -> QLPreviewItem { picture! as NSURL }

    /// The button of the game itself was pressed: it plays on behind the question.
    private func askToClose() {
        guard presentedViewController == nil else { return }
        let alert = UIAlertController(title: "Thoát game?", message: "Phần chưa lưu sẽ mất.", preferredStyle: .alert)
        alert.addAction(UIAlertAction(title: "Chơi tiếp", style: .cancel))
        alert.addAction(UIAlertAction(title: "Thoát", style: .destructive) { [weak self] _ in self?.engine.confirmClose() })
        present(alert, animated: true)
    }

    // MARK: Game data

    private func askForData() {
        spinner.stopAnimating()
        let alert = UIAlertController(
            title: "Chưa có dữ liệu game",
            message: "Hãy chọn file MaitetsuLastRun.dat để chép vào game.\n\nHoặc dùng máy tính (Finder, iTunes) hay app Tệp để chép file đó vào thư mục Maitetsu Last Run, rồi mở lại game.",
            preferredStyle: .alert)
        alert.addAction(UIAlertAction(title: "Đã chép xong", style: .default) { [weak self] _ in
            DispatchQueue.main.async { self?.begin() }
        })
        alert.addAction(UIAlertAction(title: "Chọn file", style: .default) { [weak self] _ in
            guard let self else { return }
            let picker = UIDocumentPickerViewController(forOpeningContentTypes: [.data])
            picker.delegate = self
            self.present(picker, animated: true)
        })
        present(alert, animated: true)
    }

    func documentPickerWasCancelled(_ controller: UIDocumentPickerViewController) {
        DispatchQueue.main.async { self.begin() }
    }

    func documentPicker(_ controller: UIDocumentPickerViewController, didPickDocumentsAt urls: [URL]) {
        guard let source = urls.first else { return }
        phase = .preparing
        spinner.startAnimating()
        note.text = "Đang chép dữ liệu, có thể mất vài phút…"
        Task.detached {
            let result = Result { try Self.copyData(source) }
            await MainActor.run {
                self.note.text = nil
                self.phase = .idle
                switch result {
                case .success: self.begin()
                case .failure(let error):
                    Log.write("copy failed: \(error)")
                    self.spinner.stopAnimating()
                    let alert = UIAlertController(
                        title: "Không dùng được file này",
                        message: "File không phải MaitetsuLastRun.dat, chưa tải xong, hoặc máy không đủ chỗ trống.\n\n\(error.localizedDescription)",
                        preferredStyle: .alert)
                    alert.addAction(UIAlertAction(title: "Đóng", style: .default) { _ in
                        DispatchQueue.main.async { self.begin() }
                    })
                    self.present(alert, animated: true)
                }
            }
        }
    }

    private nonisolated static func copyData(_ source: URL) throws {
        let scoped = source.startAccessingSecurityScopedResource()
        defer { if scoped { source.stopAccessingSecurityScopedResource() } }
        var failure: Error?
        var coordination: NSError?
        NSFileCoordinator().coordinate(readingItemAt: source, options: [], error: &coordination) { file in
            do {
                _ = try Game.readIndex(file)
                let target = Game.documents.appendingPathComponent("MaitetsuLastRun.dat")
                let part = Game.documents.appendingPathComponent("MaitetsuLastRun.part")
                try? FileManager.default.removeItem(at: part)
                do {
                    try FileManager.default.copyItem(at: file, to: part)
                } catch {
                    try? FileManager.default.removeItem(at: part)
                    throw error
                }
                try? FileManager.default.removeItem(at: target)
                try FileManager.default.moveItem(at: part, to: target)
            } catch {
                failure = error
            }
        }
        if let error = failure ?? coordination { throw error }
    }
}
