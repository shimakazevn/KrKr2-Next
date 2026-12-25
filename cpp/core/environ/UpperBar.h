// The bar that a game for the PC shows while the mouse is at the upper edge, for a screen without a mouse. Two fingers bring it up, two
// fingers again, a touch beside it, or some seconds without a touch let it go. The game itself only ever sees a mouse that comes and goes.
//
// World is the game as this needs it (EngineLoop.cpp, and a made-up one in mobile/tests/host/gestures.cpp):
//   Parts edge()                    what lies along the upper edge now, narrow things only
//   bool in(part, x, y)             whether that place belongs to one of them
//   bool modal()                    whether a dialog waits for an answer
//   double depth(y)                 0 at the upper edge of the picture, 1 at the lower one
//   void toEdge(), void toRest()    the mouse goes to the edge, or to a place with nothing below it
#pragma once
#include <algorithm>
#include <cstdint>
#include "EngineLoop.h"

template <typename World>
class UpperBar {
public:
    static constexpr int64_t kStay = 4000;  // milliseconds without a touch
    static constexpr int64_t kLeave = 150;  // after a touch near the edge the mouse does not stay there

    explicit UpperBar(World &world) : _world(world) {}
    bool open() const { return _open; }

    void together(int64_t now) {
        if(_open && fresh(_world.edge()).size()) return close();
        _before = _world.edge();
        _world.toEdge();
        _open = true, _since = now, _away = 0;
    }
    // True when the touch is not for the game
    bool takes(const EngineInputEvent &e, int64_t now) {
        if(e.button != 0) return false;
        if(e.type == kEngineInputPointerDown) {
            _down = true, _away = 0, _taken = false;
            if(!_open) return false;
            _since = now;
            if(_world.modal()) return _open = false;
            const auto bar = fresh(_world.edge());
            if(bar.empty()) return _open = false; // it did not come, or went by itself
            if(std::any_of(bar.begin(), bar.end(), [&](const auto &part) { return _world.in(part, e.x, e.y); })) return false;
            close();
            return _taken = true;
        }
        if(e.type == kEngineInputPointerUp) {
            _down = false, _since = now;
            if(_taken) return !(_taken = false);
            if(!_open && _world.depth(e.y) < 0.2) _away = now + kLeave;
            return false;
        }
        return e.type == kEngineInputPointerMove && _taken;
    }
    void tick(int64_t now) {
        if(_down) return;
        if(_open && now - _since >= kStay) close();
        else if(_away && now >= _away) _away = 0, _world.toRest();
    }

private:
    using Parts = decltype(std::declval<World &>().edge());
    Parts fresh(Parts now) const { // what was not there before
        now.erase(std::remove_if(now.begin(), now.end(), [&](const auto &p) { return std::find(_before.begin(), _before.end(), p) != _before.end(); }), now.end());
        return now;
    }
    void close() {
        _open = false, _away = 0;
        _world.toRest();
    }
    World &_world;
    Parts _before;
    int64_t _since = 0, _away = 0;
    bool _open = false, _down = false, _taken = false;
};
