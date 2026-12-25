// Fingers for a game that only knows a mouse. One finger is the left button. Two fingers put down together are no click at all but a wish
// of their own (EngineLoop brings up the bar at the upper edge of the game). For that a press waits until it is clear that no second finger
// comes: kWait at most, and not at all once the finger moves or goes up, so that a tap is as quick as before.
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>
#include "EngineLoop.h"

class TouchGestures {
public:
    static constexpr int64_t kWait = 220;   // milliseconds; two fingers of a hand seldom come down as one
    static constexpr int64_t kLost = 3000;  // after that a finger whose end was never told is forgotten
    static constexpr double kSlop = 24;     // points of the surface that a resting finger may move

    // send(event) goes on to the mouse; together() is called once for two fingers.
    template <typename Send, typename Together>
    void handle(const EngineInputEvent &e, int64_t now, Send &&send, Together &&together) {
        const bool down = e.type == kEngineInputPointerDown, up = e.type == kEngineInputPointerUp;
        if((!down && !up && e.type != kEngineInputPointerMove) || e.button != 0) return send(e);
        if(down && _both && now - _last > kLost) _fingers.clear();
        _last = now;
        const auto at = std::find(_fingers.begin(), _fingers.end(), e.pointer_id);
        if(down) {
            if(at != _fingers.end()) _fingers.erase(at);
            if(_fingers.empty()) _both = false;
            _fingers.push_back(e.pointer_id);
            if(_waiting && _owner != e.pointer_id) {
                _waiting = false, _pressed = false, _both = true;
                together();
            } else if(!_both && (!_pressed || _owner == e.pointer_id)) {
                _held = e, _since = now, _owner = e.pointer_id, _waiting = _pressed = true;
            }
            return;
        }
        if(at == _fingers.end()) { // a mouse without a button
            if(_fingers.empty()) send(e);
            return;
        }
        if(up) _fingers.erase(at);
        if(!_pressed || e.pointer_id != _owner) return;
        const double dx = e.x - _held.x, dy = e.y - _held.y;
        if(_waiting && !up && dx * dx + dy * dy <= kSlop * kSlop) return;
        press(send);
        if(up) _pressed = false;
        send(e);
    }
    template <typename Send>
    void tick(int64_t now, Send &&send) {
        if(now - _since >= kWait) press(send);
    }

private:
    template <typename Send>
    void press(Send &&send) {
        if(!_waiting) return;
        _waiting = false;
        send(_held);
    }
    std::vector<int32_t> _fingers;
    EngineInputEvent _held;
    int64_t _since = 0, _last = 0;
    int32_t _owner = 0;                                     // the finger that is the mouse
    bool _pressed = false, _waiting = false, _both = false; // it is down; the game was not told yet; two fingers, until all are up
};
