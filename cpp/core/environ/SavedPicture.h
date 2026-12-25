// A picture that the game was given a place for (Storages.selectFile): once it lies there whole, the app is told, to tell the user.
#pragma once
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <utility>

class SavedPicture {
public:
    static void expect(std::string path) { _path = std::move(path), _size = 0, _until = 0; } // UTF-8
    // Every frame, on the thread of the game
    static void look(int64_t now) {
        if(_path.empty() || now < _next) return;
        _next = now + 200;
        if(!_until) _until = now + 20000;
        std::error_code none;
        const auto size = std::filesystem::file_size(std::filesystem::u8path(_path), none);
        if(!none && size && size == _size) { // it does not grow any more
            const std::lock_guard<std::mutex> lock(_mutex);
            _ready = std::exchange(_path, {});
        } else if(now > _until) _path.clear();
        _size = none ? 0 : size;
    }
    // Once for each picture; from any thread
    static std::string take() {
        const std::lock_guard<std::mutex> lock(_mutex);
        return std::exchange(_ready, {});
    }

private:
    inline static std::string _path, _ready;
    inline static std::mutex _mutex;
    inline static std::uintmax_t _size = 0;
    inline static int64_t _next = 0, _until = 0;
};
