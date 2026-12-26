// Where a game on a desktop writes. The folder of the game can be that of Windows itself: nothing is ever written there. What the game keeps in
// "savedata" beside its archives lies in a folder of the app instead, under the same name for the scripts. Scripts, also those of a patch, write there and
// nowhere else on the computer, and not to what the app keeps for itself in that folder: which patches the user has agreed to, downloads, archives.
//
// Only desktops and the Switch set this (engine_mount_patches after "desktop" or "console"). Without it, as on the phones, every path stays what it is.
#pragma once
#include <atomic>
#include <filesystem>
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
    // Like under(), but as the disk has it: on Linux /home/u/App is not /home/u/app
    inline bool inside(const std::string &folder, const std::string &tidied) { return tidied.size() > folder.size() && tidied.compare(0, folder.size(), folder) == 0 && tidied[folder.size()] == '/'; }
    inline bool ofTheApp(const std::string &path) { // what is in the folder of the app and no business of a script
        const std::string &d = state().data;
        for(const char *n : { "/patches", "/state", "/cache", "/layers", "/game" })
            if(under(d + n, path) && !under(state().temp, path) && !under(state().saves, path)) return true;
        const std::string p = lower(tidy(path)), end = p.size() > 4 ? p.substr(p.size() - 4) : "";
        return (end == ".xp3" || end == ".dat") && p.rfind('/') == lower(d).size() && under(d, p);
    }
    inline bool mayWrite(const std::string &path) {
        if(!active()) return true;
        const State &s = state();
        const std::string to = place(path), p = tidy(to);
        if(path.empty() || (path[0] != '/' && !(path.size() > 1 && path[1] == ':')) || under(s.game, p) || ofTheApp(p)) return false;
        if(!inside(s.saves, p) && !inside(s.temp, p) && !inside(s.data, p) && p != s.saves && p != s.temp) return false;
#if !defined(KRKR_SWITCH) // whose card knows no links
        // A link can lead anywhere. To another folder of the user it may, but not back into the game or to what is the app's own.
        std::error_code e;
        namespace fs = std::filesystem;
        const std::string real = fs::weakly_canonical(fs::u8path(to), e).generic_u8string();
        if(e || under(s.game, real) || ofTheApp(real)) return false;
        if(to.find("..") != std::string::npos && fs::weakly_canonical(fs::u8path(p), e).generic_u8string() != real) return false;
#endif
        return true;
    }
} // namespace DataFolder
