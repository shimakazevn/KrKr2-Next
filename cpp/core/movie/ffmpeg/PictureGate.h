#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <utility>

// Decoded pictures on their way from the thread that decodes to the one that draws. Neither waits for the other without an end:
// what is thrown away (a seek) or closed wakes the decoder, and a picture that was decoded for the time before a seek does not get in.
// Picture: swap(Picture &), Clear().
template <class Picture, int N> class PictureGate {
public:
    // The decoder asks before it decodes, and gives this number back with the picture.
    uint64_t epoch() const { return _epoch.load(); }

    // How many places are free after this one, or kFull; kOld: it was decoded before a flush, or it is closed, so away with it.
    // (The decoder tries again for half a second when it hears kFull, and whoever closes waits for the decoder.)
    static constexpr int kFull = -1, kOld = -2;
    int push(Picture &picture, uint64_t epoch) {
        std::lock_guard<std::mutex> lock(_mutex);
        if(_closed || epoch != _epoch.load()) return kOld;
        if(_used >= N) return kFull;
        Picture &to = _pictures[(_first + _used) % N];
        to.Clear();
        to.swap(picture);
        ++_used;
        return N - _used;
    }
    bool pop(Picture &out) {
        std::lock_guard<std::mutex> lock(_mutex);
        if(!_used) return false;
        _pictures[_first].swap(out);
        _first = (_first + 1) % N;
        --_used;
        _room.notify_all();
        return true;
    }
    // look(first picture) while it stays there; false when there is none
    template <class Look> bool peek(Look &&look) const {
        std::lock_guard<std::mutex> lock(_mutex);
        if(!_used) return false;
        look(_pictures[_first]);
        return true;
    }
    // Free places, or -1 when there were none until the time was over, "stop" was set or it was closed.
    int waitForRoom(const volatile std::atomic_bool &stop, int milliseconds) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
        std::unique_lock<std::mutex> lock(_mutex);
        while(!_closed && _used >= N) {
            const auto now = std::chrono::steady_clock::now();
            if(stop || now >= end) return -1;
            // "stop" belongs to somebody who does not call here, so it is looked at now and then
            _room.wait_until(lock, std::min(end, now + std::chrono::milliseconds(10)));
        }
        return _closed ? -1 : N - _used;
    }
    void flush() {
        std::lock_guard<std::mutex> lock(_mutex);
        drop();
    }
    // No picture comes in any more.
    void close() {
        std::lock_guard<std::mutex> lock(_mutex);
        _closed = true;
        drop();
    }
    int used() const {
        std::lock_guard<std::mutex> lock(_mutex);
        return _used;
    }

private:
    void drop() {
        for(Picture &p : _pictures) p.Clear();
        _first = _used = 0;
        ++_epoch;
        _room.notify_all();
    }

    Picture _pictures[N];
    int _first = 0, _used = 0;
    bool _closed = false;
    std::atomic<uint64_t> _epoch{ 1 };
    mutable std::mutex _mutex;
    std::condition_variable _room;
};
