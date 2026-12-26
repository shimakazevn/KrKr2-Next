// A clock of milliseconds for a system that stops the whole program without telling it, as the Switch does for the Home menu and for sleep: what
// nobody can have seen is left out. While the program runs somebody reads it all the time, every frame at least, so a long time without
// anyone reading was none that the game was there for. It never goes back.
#pragma once
#include <cstdint>
#include <mutex>

class GapClock {
public:
    static constexpr uint64_t kGap = 2000; // longer than any frame; loading that takes longer without anyone asking for the time is no loss either
    static constexpr uint64_t kStep = 16;  // what the game sees instead

    // raw: milliseconds of the system, which never go back
    uint32_t read(uint64_t raw) {
        const std::lock_guard<std::mutex> lock(_mutex);
        if(!_begun) _begun = true, _last = raw;
        if(raw < _last) raw = _last; // another thread was faster
        if(raw - _last > kGap) _hidden += raw - _last - kStep;
        _last = raw;
        return static_cast<uint32_t>(raw - _hidden);
    }

private:
    std::mutex _mutex;
    bool _begun = false;
    uint64_t _last = 0, _hidden = 0;
};
