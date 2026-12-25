// Two quick taps end a film that fills the screen. On a computer that is done with keys and buttons that a phone does not have. The second tap is not told to the
// game, which would take it for the first line after the film.
#pragma once
#include <cstdint>
#include "EngineLoop.h"

class FilmTaps {
public:
    static constexpr int64_t kBetween = 450; // milliseconds from the end of the first tap to the second one
    static constexpr int64_t kTap = 350;     // a finger that rests longer is no tap
    static constexpr double kSlop = 48;      // nor one that moves farther than this, in points of the surface

    // For what TouchGestures lets through: true when the game shall not hear of it. film: whether one is on; end() ends it.
    template <typename End> bool takes(const EngineInputEvent &e, int64_t now, bool film, End &&end) {
        const bool down = e.type == kEngineInputPointerDown, up = e.type == kEngineInputPointerUp;
        if(e.button != 0 || (!down && !up && e.type != kEngineInputPointerMove)) return false;
        if(_ours) { // until the finger that ended it is up; a new one means that its end was never told
            if(!down) {
                _ours = !up;
                return true;
            }
            _ours = false;
        }
        if(!film) {
            _one = _down = false;
            return false;
        }
        if(down) {
            if(_one && now - _at <= kBetween) {
                _one = _down = false, _ours = true;
                end();
                return true;
            }
            _one = false, _down = true, _at = now, _x = e.x, _y = e.y;
        } else if(_down && ((e.x - _x) * (e.x - _x) + (e.y - _y) * (e.y - _y) > kSlop * kSlop || now - _at > kTap)) {
            _down = false;
        } else if(up && _down) {
            _down = false, _one = true, _at = now;
        }
        return false;
    }

private:
    bool _down = false, _one = false, _ours = false; // a finger that may be a tap; one tap is done; the finger that ended the film
    int64_t _at = 0;
    double _x = 0, _y = 0;
};
