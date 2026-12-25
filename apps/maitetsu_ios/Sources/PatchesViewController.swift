import UIKit

/// The patches that lie over the game, the highest first: hold the icon of the app, "Bản vá". What changes here counts from the next start.
final class PatchesViewController: UITableViewController {
    private var status: Patches.Status?
    private var done: (() -> Void)?

    init(done: @escaping () -> Void) {
        self.done = done
        super.init(style: .insetGrouped)
    }

    required init?(coder: NSCoder) { fatalError("not used") }

    override func viewDidLoad() {
        super.viewDidLoad()
        title = "Bản vá"
        navigationItem.rightBarButtonItem = UIBarButtonItem(barButtonSystemItem: .done, target: self, action: #selector(close))
        navigationItem.leftBarButtonItem = UIBarButtonItem(title: "Quét lại", style: .plain, target: self, action: #selector(rescan))
        work { Game.find().flatMap(Patches.open) }
    }

    @objc private func close() { dismiss(animated: true) }
    @objc private func rescan() { work { Patches.scan() } }

    override func viewDidDisappear(_ animated: Bool) {
        super.viewDidDisappear(animated)
        guard isBeingDismissed || navigationController?.isBeingDismissed == true else { return }
        done?()
        done = nil
    }

    private func work(_ what: @escaping () -> Patches.Status?) {
        Task { @MainActor in
            if let status = await Task.detached(operation: { what() }).value { self.status = status }
            tableView.reloadData()
        }
    }

    private func name(_ layer: Patches.Layer) -> String {
        switch layer.kind {
        case "download": return "Bản dịch tải về"
        case "xp3": return "patch.xp3 của bạn"
        case "dat": return "patch.dat của bạn"
        case "patch3": return "patch3.xp3 của bạn"
        default: return "Dữ liệu game gốc"
        }
    }

    private func state(_ layer: Patches.Layer) -> String {
        if !layer.there { return "Không có" }
        if layer.active { return "Đang dùng" }
        switch layer.problem {
        case "damaged", "gone": return "File hỏng hoặc chép chưa xong, không dùng"
        case "older than the data": return "Cũ hơn bản có sẵn trong dữ liệu game, không dùng"
        case "other data": return "Dành cho bản dữ liệu game khác, không dùng"
        default: return "Đang tắt"
        }
    }

    private var look: String {
        switch Patches.checked {
        case "none", "offer": return "Lần kiểm tra gần nhất: đã hỏi được máy chủ."
        case "skipped": return "Có bản dịch mới mà bạn đã chọn bỏ qua."
        case "needsapp": return "Có bản dịch mới, nhưng cần cập nhật app trước."
        case "unset": return "Chưa có máy chủ bản dịch. App sẽ tự kiểm tra khi có."
        case "otherdata": return "Có bản dịch mới, nhưng không dành cho bản dữ liệu game này."
        case "invalid", "unsigned", "old", "channel": return "Máy chủ trả lời sai, game vẫn dùng bản hiện có."
        case "offline": return "Không hỏi được máy chủ, game vẫn dùng bản hiện có."
        default: return "Chưa kiểm tra bản dịch mới."
        }
    }

    override func numberOfSections(in tableView: UITableView) -> Int { status == nil ? 0 : 2 }
    override func tableView(_ tableView: UITableView, numberOfRowsInSection section: Int) -> Int {
        section == 0 ? status?.layers.count ?? 0 : 1
    }

    override func tableView(_ tableView: UITableView, titleForFooterInSection section: Int) -> String? {
        guard section == 0, let status else { return (self.status.map { $0.gaveup.isEmpty ? "" : "Bản \($0.gaveup) không mở được game hai lần liền nên đã được bỏ.\n" } ?? "") + look }
        return !Patches.running.isEmpty && Patches.running != status.key
            ? "Bản vá đã đổi. Hãy thoát hẳn game rồi mở lại để áp dụng."
            : "Lớp ở trên thắng lớp ở dưới khi có cùng một file. Thay đổi ở đây có hiệu lực từ lần mở game sau."
    }

    override func tableView(_ tableView: UITableView, cellForRowAt at: IndexPath) -> UITableViewCell {
        let cell = UITableViewCell(style: .subtitle, reuseIdentifier: nil)
        guard let status else { return cell }
        if at.section == 1 {
            cell.textLabel?.text = status.restore ? "Quay lại bản \(status.previous)" : "Quay lại bản tải về trước"
            cell.textLabel?.isEnabled = status.restore
            return cell
        }
        let layer = status.layers[at.row]
        cell.selectionStyle = .none
        cell.textLabel?.text = name(layer)
        cell.detailTextLabel?.numberOfLines = 0
        var lines = [state(layer)]
        if layer.there {
            if !layer.version.isEmpty { lines.append("Phiên bản \(layer.version)") }
            if layer.size > 0 { lines.append(ByteCountFormatter.string(fromByteCount: Int64(layer.size), countStyle: .file)) }
            lines.append(URL(fileURLWithPath: layer.path).lastPathComponent)
            if !layer.sha256.isEmpty { lines.append("SHA-256 \(layer.sha256)") }
            if layer.kind != "base" {
                let toggle = UISwitch()
                toggle.isOn = !layer.off && layer.agreed
                toggle.isEnabled = layer.problem.isEmpty
                toggle.tag = at.row
                toggle.addTarget(self, action: #selector(turned), for: .valueChanged)
                cell.accessoryView = toggle
            }
        }
        cell.detailTextLabel?.text = lines.joined(separator: "\n")
        return cell
    }

    override func tableView(_ tableView: UITableView, didSelectRowAt at: IndexPath) {
        tableView.deselectRow(at: at, animated: true)
        if at.section == 1, status?.restore == true { work { Patches.restore() } }
    }

    @objc private func turned(_ toggle: UISwitch) {
        guard let layer = status?.layers[toggle.tag] else { return }
        let on = toggle.isOn
        guard on, !layer.agreed else { return work { Patches.turn(layer.kind, on: on) } }
        let alert = UIAlertController(title: Self.question, message: Self.warning(layer), preferredStyle: .alert)
        alert.addAction(UIAlertAction(title: "Không dùng", style: .cancel) { [weak self] _ in self?.rescan() })
        alert.addAction(UIAlertAction(title: "Dùng", style: .default) { [weak self] _ in
            self?.work {
                _ = Patches.agree(layer)
                return Patches.turn(layer.kind, on: true)
            }
        })
        present(alert, animated: true)
    }

    static let question = "Dùng bản vá này?"
    static func warning(_ layer: Patches.Layer) -> String {
        "Tìm thấy \(URL(fileURLWithPath: layer.path).lastPathComponent)\n\nBản vá không chỉ có chữ và hình: nó có thể chứa cả mã chạy trong game. Chỉ dùng khi bạn tin nơi đã lấy nó.\n\nĐổi lại sau: giữ biểu tượng game, chọn Bản vá."
    }
}
