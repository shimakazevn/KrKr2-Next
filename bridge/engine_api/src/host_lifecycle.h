//
// What a host asks for on its own thread and the engine does on another one, at the start of a frame. Nothing here waits, and nothing
// knows the engine: mobile/tests/host tests it alone.
//
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <utility>

namespace krkr::host {

    // The size that the picture should have. Only the last one counts, however many come before the next frame.
    class SizeRequest {
    public:
        void ask(uint32_t width, uint32_t height) { _size.store(uint64_t{ width } << 32 | height); }
        std::optional<std::pair<uint32_t, uint32_t>> take() {
            const uint64_t s = _size.exchange(0); // both at once: a size that comes meanwhile is not torn apart
            if(!(s >> 32) || !static_cast<uint32_t>(s)) return std::nullopt;
            return std::pair{ static_cast<uint32_t>(s >> 32), static_cast<uint32_t>(s) };
        }

    private:
        std::atomic<uint64_t> _size{ 0 };
    };

    // Whether the app is in front. The last word counts: going away and coming back before a frame changes nothing, and the engine is
    // never told to go on after it was told to stop.
    class Presence {
    public:
        enum class Change { None, Leaves, Returns };
        void ask(bool inFront) { _wanted.store(inFront); }
        bool wanted() const { return _wanted.load(); }
        // For the thread of the engine.
        Change take() {
            const bool to = _wanted.load();
            if(to == _now) return Change::None;
            _now = to;
            return to ? Change::Returns : Change::Leaves;
        }

    private:
        std::atomic<bool> _wanted{ true };
        bool _now = true;
    };

    // Who may draw to the screen. Each surface gets a number when it is given; only its own number takes it away again, so that a late
    // farewell of an older one does not hit the one that came after it.
    class SurfaceOwner {
    public:
        // What is called runs while nobody else can give or take.
        template <class Set> uint64_t give(Set &&set) {
            std::lock_guard<std::mutex> lock(_mutex);
            set();
            return _owner = ++_last;
        }
        // Something for the surface with this number, if it still is the one.
        template <class Use> bool use(uint64_t number, Use &&what) {
            std::lock_guard<std::mutex> lock(_mutex);
            if(!number || number != _owner) return false;
            what();
            return true;
        }
        template <class Take> bool revoke(uint64_t number, Take &&take) {
            std::lock_guard<std::mutex> lock(_mutex);
            if(!number || number != _owner) return false;
            take();
            _owner = 0;
            return true;
        }
        uint64_t owner() const {
            std::lock_guard<std::mutex> lock(_mutex);
            return _owner;
        }

    private:
        mutable std::mutex _mutex;
        uint64_t _owner = 0, _last = 0;
    };

} // namespace krkr::host
