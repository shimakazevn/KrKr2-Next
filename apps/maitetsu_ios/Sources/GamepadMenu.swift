import GameController
import UIKit

/// What the buttons of a pad do: kept by the app.
enum GamepadButtons {
    /// The order of engine_set_gamepad_buttons(), and the bits of Gamepads.buttons(of:); the triggers have none
    static let names = ["A", "B", "X", "Y", "L1", "R1", "L2", "R2", "Select", "Start", "L3", "R3"]
    static let bits: [UInt32] = [0x1000, 0x2000, 0x4000, 0x8000, 0x100, 0x200, 0, 0, 0x20, 0x10, 0x40, 0x80]
    static let first: [Int32] = [0x0D, 0x1B, 0x21, 0x75, 0x71, 0x11, 0x72, 0x11, 0x77, -1, 0, 0]
    /// The keys of the game on a PC
    static let actions: [(code: Int32, name: String)] = [
        (0x0D, "Xác nhận, câu tiếp"), (0x1B, "Quay lại, menu"), (0x21, "Xem lại thoại"), (0x75, "Tự chạy"), (0x11, "Giữ để tua nhanh"), (0x76, "Bật hoặc tắt tua nhanh"),
        (0x71, "Lưu tại đây (có hỏi)"), (0x72, "Màn hình tải"), (0x77, "Cài đặt của game"), (0x7A, "Lưu nhanh"), (0x7B, "Tải nhanh"), (-1, "Chỉnh nút tay cầm"), (0, "Không làm gì")
    ]
    private static let key = "gamepadButtons"

    static var codes: [Int32] {
        get {
            let kept = (UserDefaults.standard.array(forKey: key) as? [Int] ?? []).map { Int32(truncatingIfNeeded: $0) }
            guard kept.count == first.count else { return first }
            return zip(kept, first).map { code, first in actions.contains { $0.code == code } ? code : first }
        }
        set {
            UserDefaults.standard.set(newValue.map { Int($0) }, forKey: key)
            apply()
        }
    }

    static func reset() {
        UserDefaults.standard.removeObject(forKey: key)
        apply()
    }

    static func apply() { _ = engine_set_gamepad_buttons(codes) }
    static func name(of code: Int32) -> String { actions.first { $0.code == code }?.name ?? "" }
}

/// The box for it. The pad works it, too: arrows, A and B; another button shows its row, for makers write other names on them.
final class GamepadMenuViewController: UITableViewController {
    private var chosen: Int? // the button whose action is being chosen
    private var row = 0
    private var last: UInt32 = .max // what is held when the box opens does not count
    private var link: CADisplayLink?

    init() { super.init(style: .insetGrouped) }
    required init?(coder: NSCoder) { fatalError("not used") }

    override func viewDidLoad() {
        super.viewDidLoad()
        navigationItem.rightBarButtonItem = UIBarButtonItem(barButtonSystemItem: .done, target: self, action: #selector(close))
        show(nil)
    }

    override func viewWillAppear(_ animated: Bool) {
        super.viewWillAppear(animated)
        link = CADisplayLink(target: self, selector: #selector(read))
        link?.add(to: .main, forMode: .common)
    }

    override func viewDidDisappear(_ animated: Bool) {
        super.viewDidDisappear(animated)
        link?.invalidate()
        link = nil
    }

    private func show(_ button: Int?) {
        let before = chosen
        chosen = button
        title = button.map { "Nút \(GamepadButtons.names[$0]) làm gì?" } ?? "Nút tay cầm"
        navigationItem.leftBarButtonItem = button == nil ? UIBarButtonItem(title: "Về mặc định", style: .plain, target: self, action: #selector(reset))
            : UIBarButtonItem(title: "Quay lại", style: .plain, target: self, action: #selector(back))
        row = button.map { b in GamepadButtons.actions.firstIndex { $0.code == GamepadButtons.codes[b] } ?? 0 } ?? before ?? 0
        tableView.reloadData()
        select()
    }

    private func select() { tableView.selectRow(at: IndexPath(row: row, section: 0), animated: false, scrollPosition: .middle) }

    @objc private func close() { dismiss(animated: true) }
    @objc private func back() { show(nil) }
    @objc private func reset() {
        GamepadButtons.reset()
        show(nil)
    }

    @objc private func read() {
        let held = GCController.controllers().compactMap(\.extendedGamepad).reduce(UInt32(0)) { $0 | Gamepads.buttons(of: $1) }
        let pressed = held & ~last
        last = held
        let count = tableView(tableView, numberOfRowsInSection: 0)
        if pressed & 0x1 != 0 { row = max(row - 1, 0); select() }
        else if pressed & 0x2 != 0 { row = min(row + 1, count - 1); select() }
        else if pressed & 0x1000 != 0 { tableView(tableView, didSelectRowAt: IndexPath(row: row, section: 0)) }
        else if pressed & 0x2000 != 0 { chosen == nil ? close() : back() }
        else if chosen == nil, let i = GamepadButtons.bits.firstIndex(where: { pressed & $0 != 0 }) { row = i; select() }
    }

    override func tableView(_ tableView: UITableView, numberOfRowsInSection section: Int) -> Int {
        chosen == nil ? GamepadButtons.names.count : GamepadButtons.actions.count
    }

    override func tableView(_ tableView: UITableView, cellForRowAt indexPath: IndexPath) -> UITableViewCell {
        let cell = UITableViewCell(style: .value1, reuseIdentifier: nil)
        if let chosen {
            let action = GamepadButtons.actions[indexPath.row]
            cell.textLabel?.text = action.name
            cell.accessoryType = action.code == GamepadButtons.codes[chosen] ? .checkmark : .none
        } else {
            cell.textLabel?.text = GamepadButtons.names[indexPath.row]
            cell.detailTextLabel?.text = GamepadButtons.name(of: GamepadButtons.codes[indexPath.row])
        }
        return cell
    }

    override func tableView(_ tableView: UITableView, didSelectRowAt indexPath: IndexPath) {
        guard let button = chosen else { return show(indexPath.row) }
        var codes = GamepadButtons.codes
        codes[button] = GamepadButtons.actions[indexPath.row].code
        GamepadButtons.codes = codes
        show(nil)
    }
}
