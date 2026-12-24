//---------------------------------------------------------------------------
// A clock of milliseconds that stands still while the app is in the background, and goes on where it stopped.
// It never goes back, whichever thread reads it while another one stops it or lets it go on.
//---------------------------------------------------------------------------
#pragma once

#include <atomic>
#include <cstdint>

class PausableClock {
public:
    // now(): the clock of the system, which never goes back
    template <class Now> uint32_t read(Now &&now) const {
        for(uint64_t s = _state.load();;) {
            if(s & kStopped) return static_cast<uint32_t>(s);
            if(s & kStopping) { // a few instructions long
                s = _state.load();
                continue;
            }
            const uint32_t at = now() - static_cast<uint32_t>(s);
            const uint64_t after = _state.load();
            if(after == s) return at; // else it was stopped or let go meanwhile: "at" may lie before what others have seen
            s = after;
        }
    }
    template <class Now> void stop(Now &&now) {
        for(uint64_t s = _state.load(); !(s & (kStopped | kStopping));) {
            // First nobody may read any more, then the time is taken: what others have seen lies before it.
            if(!_state.compare_exchange_weak(s, s | kStopping)) continue;
            _state.store(kStopped | static_cast<uint32_t>(now() - static_cast<uint32_t>(s)));
            return;
        }
    }
    template <class Now> void go(Now &&now) {
        for(uint64_t s = _state.load(); s & kStopped;) {
            if(_state.compare_exchange_weak(s, static_cast<uint32_t>(now() - static_cast<uint32_t>(s)))) return;
        }
    }
    bool stopped() const { return (_state.load() & kStopped) != 0; }

private:
    static constexpr uint64_t kStopped = uint64_t{ 1 } << 32, kStopping = uint64_t{ 1 } << 33;
    std::atomic<uint64_t> _state{ 0 }; // stopped: the time that it shows; else what the system's clock is ahead
};
