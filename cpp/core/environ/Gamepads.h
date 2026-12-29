// Game controllers, as the host tells of them (engine_set_gamepad), made into keys with their repeats. They are at once the
// keys that KAG would make of VK_PADLEFT... and VK_PAD1... by its table: here that table is never asked, and so the user can say what each button does. Costs nothing while there is no pad.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

struct GamepadState {
    enum : uint32_t { Up = 0x1, Down = 0x2, Left = 0x4, Right = 0x8, Start = 0x10, Back = 0x20, LeftThumb = 0x40, RightThumb = 0x80, LeftShoulder = 0x100, RightShoulder = 0x200,
                      A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000 }; // the bits of XInput
    uint32_t buttons = 0;
    std::array<float, 6> axes{}; // left x y, right x y: -1...1, up and right are more; left and right trigger: 0...1
};

class Gamepads {
public:
    static constexpr int kArrows = 4, kButtons = 12, kKeys = kArrows + kButtons; // left up right down, then A B X Y L1 R1 L2 R2 Select Start L3 R3
    static constexpr int kNothing = 0, kMenu = -1;            // instead of a key: the app shows where the user sets the buttons
    static constexpr int kReturn = 0x0D;
    static constexpr int64_t kHold = 500, kAgain = 70;        // milliseconds until a key that is held comes again, and from then on
    static constexpr int64_t kBoth = 2000;                    // Select and Start held together: the box for the buttons, whatever they do otherwise
    static constexpr int64_t kTwice = 450;                    // between two presses that end a film
    static constexpr float kOn = 0.5f, kOff = 0.35f;          // how far a stick or a trigger goes to count, and to stop counting
    static constexpr size_t kMost = 4;

    static Gamepads &shared() {
        static Gamepads g;
        return g;
    }
    // What the buttons do: virtual keys, kNothing or kMenu. The game goes on as if all had been let go.
    void bind(const std::array<int, kButtons> &codes) {
        release();
        const std::lock_guard<std::mutex> lock(_mutex);
        _next = codes, _rebound = true;
    }
    // Whether the last thing that was pressed is a button, not the screen
    bool steers() const { return _steers; }
    void touched() { _steers = false; }
    bool takeMenu() {
        const std::lock_guard<std::mutex> lock(_mutex);
        return std::exchange(_menu, false);
    }
    // From the host, on any thread, whenever something of a pad changes
    void set(int32_t id, const GamepadState &s) {
        const std::lock_guard<std::mutex> lock(_mutex);
        auto p = std::find_if(_pads.begin(), _pads.end(), [&](const Pad &q) { return q.id == id; });
        if(p == _pads.end()) {
            if(_pads.size() >= kMost) return;
            _pads.push_back({ id });
            p = _pads.end() - 1;
        }
        const uint32_t held = keysOf(s, p->held);
        for(int k = kArrows; k < kKeys; ++k) if((held & ~p->held) >> k & 1 && _codes[static_cast<size_t>(k - kArrows)] == kReturn) ++_confirmed;
        p->held = held;
        p->muted &= held;
        follow();
    }
    void remove(int32_t id) {
        const std::lock_guard<std::mutex> lock(_mutex);
        _pads.erase(std::remove_if(_pads.begin(), _pads.end(), [&](const Pad &q) { return q.id == id; }), _pads.end());
        follow();
    }
    // Nothing counts as pressed any more: the app is not in front, or a box of its own is open. What is held down has to be let go first.
    void release() {
        const std::lock_guard<std::mutex> lock(_mutex);
        for(auto &p : _pads) p.muted |= p.held;
        _first = 0;
        follow();
    }

    // On the thread of the game, every frame: send(key code, whether it goes down, whether it only comes again)
    template <typename Send> void tick(int64_t now, Send &&send) {
        std::vector<std::pair<int, bool>> changes;
        std::array<int, kButtons> codes;
        uint32_t again = 0;
        {
            const std::lock_guard<std::mutex> lock(_mutex);
            if(_pads.empty() && _changes.empty()) return;
            const bool both = std::any_of(_pads.begin(), _pads.end(), [](const Pad &p) { return (p.held & kPair) == kPair; });
            if(!both) _both = 0;
            else if(!_both) _both = now;
            else if(_both > 0 && now - _both >= kBoth) _both = -1, _menu = true; // once
            changes.swap(_changes);
            uint32_t fresh = 0; // a key that went down now is let go a frame later: games ask whether it is held while they handle it
            for(size_t i = 0; i < changes.size(); ++i) {
                if(changes[i].second) fresh |= 1u << changes[i].first;
                else if(fresh >> changes[i].first & 1) {
                    _changes.assign(changes.begin() + static_cast<std::ptrdiff_t>(i), changes.end()), changes.resize(i);
                    break;
                }
            }
            codes = _codes; // what was let go before new ones came still goes by the old ones
            const bool waited = !_changes.empty();
            follow(); // what found no room before
            if(_rebound && !waited) _codes = _next, _rebound = false;
            for(const auto &[key, down] : changes) if(down && key >= kArrows && codes[static_cast<size_t>(key - kArrows)] == kMenu) _menu = true;
            for(const auto &[key, down] : changes) {
                if(down) _last = key, _since = now, _times = 0;
                else if(key == _last) _last = -1;
            }
            // Save and load never repeat while held: groping for a button
            // must not save or load over and over.
            const int last_code = _last < 0 ? 0 : (_last < kArrows ? 0x25 + _last : codes[static_cast<size_t>(_last - kArrows)]);
            if(_last >= 0 && last_code != 0x71 && last_code != 0x72 && now - _since >= kHold && (now - _since - kHold) / kAgain >= _times) _times = (now - _since - kHold) / kAgain + 1, again = 1u << _last;
        }
        const auto code = [&](int key) { return key < kArrows ? 0x25 + key : codes[static_cast<size_t>(key - kArrows)]; };
        if(!changes.empty()) _steers = true;
        for(const auto &[key, down] : changes) if(code(key) > 0) send(code(key), down, false); // without the lock: it goes into the game
        for(int k = 0; k < kKeys; ++k) if(again >> k & 1 && code(k) > 0) send(code(k), true, true);
    }
    // The button that confirms was pressed twice, quickly, both times while a film was on
    bool confirmedTwice(int64_t now, bool film) {
        const std::lock_guard<std::mutex> lock(_mutex);
        const int n = std::exchange(_confirmed, 0);
        if(!film) _first = 0;
        if(!film || !n) return false;
        if(n > 1 || (_first && now - _first <= kTwice)) {
            _first = 0;
            return true;
        }
        _first = now;
        return false;
    }

private:
    static constexpr size_t kWaiting = 16; // while the game loads something nobody listens; it should not get all of that afterwards
    static constexpr uint32_t kPair = 3u << (kArrows + 8);
    struct Pad {
        int32_t id = 0;
        uint32_t held = 0, muted = 0; // keys that are held down, and those of them that do not count
    };
    static uint32_t keysOf(const GamepadState &s, uint32_t before) {
        static constexpr uint32_t of[kKeys] = { S::Left, S::Up, S::Right, S::Down, S::A, S::B, S::X, S::Y, S::LeftShoulder, S::RightShoulder, 0, 0, S::Back, S::Start, S::LeftThumb, S::RightThumb };
        uint32_t keys = 0;
        for(int k = 0; k < kKeys; ++k) if(s.buttons & of[k]) keys |= 1u << k;
        const auto beyond = [&](int key, float v) { if(std::isfinite(v) && v >= (before >> key & 1 ? kOff : kOn)) keys |= 1u << key; };
        beyond(0, -s.axes[0]), beyond(2, s.axes[0]), beyond(1, s.axes[1]), beyond(3, -s.axes[1]);
        beyond(10, s.axes[4]), beyond(11, s.axes[5]);
        if((keys & 5) == 5) keys &= ~5u; // both ways is none
        if((keys & 10) == 10) keys &= ~10u;
        return keys;
    }
    void follow() {
        uint32_t keys = 0;
        for(const auto &p : _pads) keys |= p.held & ~p.muted;
        for(int k = 0; k < kKeys; ++k) if((keys ^ _keys) >> k & 1 && _changes.size() < kWaiting) _changes.push_back({ k, (keys >> k & 1) != 0 }), _keys ^= 1u << k;
    }
    using S = GamepadState;
    std::mutex _mutex;
    // Return, Escape, PageUp (what was said before), F6 (goes on by itself), F2 (save), Control (skips while it is held), F3 (load), Control, F8 (settings of the game)
    std::array<int, kButtons> _codes{ kReturn, 0x1B, 0x21, 0x75, 0x71, 0x11, 0x72, 0x11, 0x77, kMenu, kNothing, kNothing }, _next{};
    bool _rebound = false, _menu = false;
    std::atomic<bool> _steers{ false };
    std::vector<Pad> _pads;
    std::vector<std::pair<int, bool>> _changes; // that the game has not heard of yet: none is lost, however short it was
    uint32_t _keys = 0;                         // as the game will know them after those
    int _last = -1, _confirmed = 0;             // the key that comes again
    int64_t _since = 0, _times = 0, _first = 0, _both = 0;
};
