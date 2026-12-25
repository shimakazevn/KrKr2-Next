// Game controllers, as the host tells of them (engine_set_gamepad), made into the keys VK_PADLEFT... and VK_PAD1... that Kirikiri has for them on a PC, with their
// repeats. What those do is up to the game: it has a table for it (padKeyMap of KAG, -padbtn1=... to -padbtn10=...). Costs nothing while there is no pad.
#pragma once
#include <algorithm>
#include <array>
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
    static constexpr int kKeys = 14;                          // left up right down, then the buttons 1 to 10: A B X Y L R Select Start and the two sticks
    static constexpr int64_t kHold = 500, kAgain = 70;        // milliseconds until a key that is held comes again, and from then on
    static constexpr int64_t kTwice = 450;                    // between two presses that end a film
    static constexpr float kOn = 0.5f, kOff = 0.35f;          // how far a stick or a trigger goes to count, and to stop counting
    static constexpr size_t kMost = 4;
    static int code(int key) { return key < 4 ? 0x1B5 + key : 0x1C0 + key - 4; } // VK_PADLEFT, VK_PAD1

    static Gamepads &shared() {
        static Gamepads g;
        return g;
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
        if(held & ~p->held & kConfirm) ++_confirmed;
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
        uint32_t again = 0;
        {
            const std::lock_guard<std::mutex> lock(_mutex);
            if(_pads.empty() && _changes.empty()) return;
            changes.swap(_changes);
            for(const auto &[key, down] : changes) {
                if(down) _last = key, _since = now, _times = 0;
                else if(key == _last) _last = -1;
            }
            if(_last >= 0 && now - _since >= kHold && (now - _since - kHold) / kAgain >= _times) _times = (now - _since - kHold) / kAgain + 1, again = 1u << _last;
        }
        for(const auto &[key, down] : changes) send(code(key), down, false); // without the lock: it goes into the game
        for(int k = 0; k < kKeys; ++k) if(again >> k & 1) send(code(k), true, true);
    }
    // Button 1 was pressed twice, quickly, both times while a film was on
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
    static constexpr uint32_t kConfirm = 1u << 4;
    struct Pad {
        int32_t id = 0;
        uint32_t held = 0, muted = 0; // keys that are held down, and those of them that do not count
    };
    static uint32_t keysOf(const GamepadState &s, uint32_t before) {
        static constexpr uint32_t of[kKeys] = { S::Left, S::Up, S::Right, S::Down, S::A, S::B, S::X, S::Y, S::LeftShoulder, S::RightShoulder, S::Back, S::Start, S::LeftThumb, S::RightThumb };
        uint32_t keys = 0;
        for(int k = 0; k < kKeys; ++k) if(s.buttons & of[k]) keys |= 1u << k;
        const auto beyond = [&](int key, float v) { if(std::isfinite(v) && v >= (before >> key & 1 ? kOff : kOn)) keys |= 1u << key; };
        beyond(0, -s.axes[0]), beyond(2, s.axes[0]), beyond(1, s.axes[1]), beyond(3, -s.axes[1]);
        beyond(8, s.axes[4]), beyond(9, s.axes[5]); // the triggers are as the buttons above them
        if((keys & 5) == 5) keys &= ~5u; // both ways is none
        if((keys & 10) == 10) keys &= ~10u;
        return keys;
    }
    void follow() {
        uint32_t keys = 0;
        for(const auto &p : _pads) keys |= p.held & ~p.muted;
        for(int k = 0; k < kKeys; ++k) if((keys ^ _keys) >> k & 1 && _changes.size() < 256) _changes.push_back({ k, (keys >> k & 1) != 0 }), _keys ^= 1u << k;
    }
    using S = GamepadState;
    std::mutex _mutex;
    std::vector<Pad> _pads;
    std::vector<std::pair<int, bool>> _changes; // that the game has not heard of yet: none is lost, however short it was
    uint32_t _keys = 0;                         // as the game will know them after those
    int _last = -1, _confirmed = 0;             // the key that comes again
    int64_t _since = 0, _times = 0, _first = 0;
};
