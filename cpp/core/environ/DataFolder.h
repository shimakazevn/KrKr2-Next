// Where a game on a desktop writes. The folder of the game can be that of Windows itself: nothing is ever written there. What the game keeps in
// "savedata" beside its archives lies in a folder of the app instead, under the same name for the scripts, and every other attempt to write into
// the folder of the game is refused.
//
// Only desktops and the Switch set this (engine_mount_patches after "desktop" or "console"). Without it, as on the phones, every path stays what it is.
#pragma once
#include <atomic>
#include <string>
#include <vector>

namespace DataFolder {
    struct State {
        std::atomic<bool> on{ false };
        std::string game, data, saves, temp; // set before the game starts, only read afterwards
    };
    inline State &state() { static State s; return s; }
    inline bool active() { return state().on.load(std::memory_order_acquire); }

    // One slash between names, no "." and "..", none at the end
    inline std::string tidy(const std::string &path) {
        std::vector<std::string> parts;
        std::string part;
        const auto done = [&] {
            if(part == "..") { if(!parts.empty()) parts.pop_back(); }
            else if(!part.empty() && part != ".") parts.push_back(part);
            part.clear();
        };
        for(const char c : path) {
            if(c == '/' || c == '\\') done();
            else part += c;
        }
        done();
        std::string out;
        const bool drive = !parts.empty() && parts[0].size() == 2 && parts[0][1] == ':'; // tests on Windows
        for(size_t i = 0; i < parts.size(); ++i) out += (i || !drive ? "/" : "") + parts[i];
        return out.empty() ? "/" : out;
    }
    // Storage names are in small letters, folders of Windows are not
    inline std::string lower(std::string s) {
        for(char &c : s) if(c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        return s;
    }
    inline bool under(const std::string &folder, const std::string &path) {
        const std::string f = lower(tidy(folder)), p = lower(tidy(path));
        return f == "/" || p == f || (p.size() > f.size() && p.compare(0, f.size(), f) == 0 && p[f.size()] == '/');
    }

    // saves, temp: inside of data when they are not given
    inline void open(const std::string &game, const std::string &data, const std::string &saves = {}, const std::string &temp = {}) {
        state().game = tidy(game), state().data = tidy(data);
        state().saves = saves.empty() ? state().data + "/savedata" : tidy(saves);
        state().temp = temp.empty() ? state().data + "/temp" : tidy(temp);
        state().on.store(true, std::memory_order_release);
    }
    inline const std::string &data() { return state().data; }
    inline const std::string &saves() { return state().saves; }
    inline const std::string &temp() { return state().temp; }

    // Where a local path really lies
    inline std::string place(const std::string &path) {
        if(!active()) return path;
        const std::string kept = state().game + "/savedata", p = tidy(path);
        return under(kept, p) ? state().saves + p.substr(kept.size()) : path;
    }
    inline bool mayWrite(const std::string &path) { return !active() || !under(state().game, place(path)); }
} // namespace DataFolder
