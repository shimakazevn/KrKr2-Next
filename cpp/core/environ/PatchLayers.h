// Which patches lie over the game data, and how the translation is kept up to date. For Android and iOS alike; the hosts only fetch and ask.
//
// Layers, the highest first. The same path inside: the higher one wins, whatever the archives are called.
//   download   the published patch, in <game>/update/patch3_<version>.xp3
//   xp3        patch.xp3 of the user, beside the data file, or in the folder of the app
//   dat        patch.dat of the user, archives in one file as the game data itself
//   base       the game data with the patch that came in it; never written to
//
// What is chosen stands in <game>/update/state.txt, which is always replaced as a whole. A new patch is written beside the old one and only the
// state says which one counts, so that an end in the middle leaves the old one in use. Nothing of the user is moved or deleted.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace patches {
    namespace fs = std::filesystem;
    inline fs::path at(const std::string &utf8) { return fs::u8path(utf8); }
    inline std::string name(const fs::path &p) { return p.generic_u8string(); }

    class Sha256 {
    public:
        void add(const void *data, size_t n) {
            const auto *p = static_cast<const uint8_t *>(data);
            _length += n;
            while(n) {
                const size_t k = std::min(n, sizeof _block - _used);
                std::memcpy(_block + _used, p, k);
                _used += k, p += k, n -= k;
                if(_used == sizeof _block) turn(), _used = 0;
            }
        }
        void add(const std::string &s) { add(s.data(), s.size()); }
        std::string hex() {
            const uint64_t bits = _length * 8;
            const uint8_t one = 0x80, none = 0;
            add(&one, 1);
            while(_used != 56) add(&none, 1);
            uint8_t end[8];
            for(int i = 0; i < 8; ++i) end[i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
            add(end, 8);
            char s[65];
            for(int i = 0; i < 8; ++i) std::snprintf(s + 8 * i, 9, "%08x", _h[i]);
            return s;
        }

    private:
        static uint32_t r(uint32_t x, int n) { return x >> n | x << (32 - n); }
        void turn() {
            static const uint32_t k[64] = {
                0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
                0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
                0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
                0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
                0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
                0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
            uint32_t w[64], v[8];
            for(int i = 0; i < 16; ++i) w[i] = uint32_t(_block[4 * i]) << 24 | uint32_t(_block[4 * i + 1]) << 16 | uint32_t(_block[4 * i + 2]) << 8 | _block[4 * i + 3];
            for(int i = 16; i < 64; ++i)
                w[i] = w[i - 16] + (r(w[i - 15], 7) ^ r(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (r(w[i - 2], 17) ^ r(w[i - 2], 19) ^ w[i - 2] >> 10);
            std::memcpy(v, _h, sizeof v);
            for(int i = 0; i < 64; ++i) {
                const uint32_t a = v[7] + (r(v[4], 6) ^ r(v[4], 11) ^ r(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
                const uint32_t b = (r(v[0], 2) ^ r(v[0], 13) ^ r(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
                v[7] = v[6], v[6] = v[5], v[5] = v[4], v[4] = v[3] + a, v[3] = v[2], v[2] = v[1], v[1] = v[0], v[0] = a + b;
            }
            for(int i = 0; i < 8; ++i) _h[i] += v[i];
        }
        uint32_t _h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
        uint8_t _block[64] = {};
        size_t _used = 0;
        uint64_t _length = 0;
    };

    // A flat object of JSON: texts, whole numbers and true or false by name. Anything deeper is read over. Nothing at the least mistake.
    class Json {
    public:
        static std::optional<std::map<std::string, std::string>> read(const std::string &text) {
            Json j(text);
            std::map<std::string, std::string> out;
            if(text.size() > 65536 || !j.object(&out, 0)) return std::nullopt;
            j.space();
            return j._at == text.size() ? std::optional(out) : std::nullopt;
        }
        static std::string quoted(const std::string &s) {
            std::string out = "\"";
            for(const unsigned char c : s) {
                char u[8];
                if(c == '"' || c == '\\') out += '\\', out += static_cast<char>(c);
                else if(c < 0x20) std::snprintf(u, sizeof u, "\\u%04x", c), out += u;
                else out += static_cast<char>(c);
            }
            return out + "\"";
        }

    private:
        explicit Json(const std::string &s) : _s(s) {}
        void space() { while(_at < _s.size() && std::strchr(" \t\r\n", _s[_at]) && _s[_at]) ++_at; }
        bool take(char c) { space(); return _at < _s.size() && _s[_at] == c && ++_at; }
        bool string(std::string &out) {
            if(!take('"')) return false;
            out.clear();
            while(_at < _s.size()) {
                const unsigned char c = static_cast<unsigned char>(_s[_at++]);
                if(c == '"') return true;
                if(c < 0x20) return false;
                if(c != '\\') { out += static_cast<char>(c); continue; }
                if(_at >= _s.size()) return false;
                const char e = _s[_at++];
                if(e == 'u') {
                    uint32_t u = 0;
                    if(!hex(u)) return false;
                    if(u >= 0xD800 && u < 0xDC00) {
                        uint32_t low = 0;
                        if(_s.compare(_at, 2, "\\u") != 0 || (_at += 2, !hex(low)) || low < 0xDC00 || low > 0xDFFF) return false;
                        u = 0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00);
                    } else if(u >= 0xDC00 && u < 0xE000) return false;
                    if(u < 0x80) out += static_cast<char>(u);
                    else if(u < 0x800) out += static_cast<char>(0xC0 | u >> 6), out += static_cast<char>(0x80 | (u & 63));
                    else if(u < 0x10000) out += static_cast<char>(0xE0 | u >> 12), out += static_cast<char>(0x80 | (u >> 6 & 63)), out += static_cast<char>(0x80 | (u & 63));
                    else out += static_cast<char>(0xF0 | u >> 18), out += static_cast<char>(0x80 | (u >> 12 & 63)), out += static_cast<char>(0x80 | (u >> 6 & 63)), out += static_cast<char>(0x80 | (u & 63));
                    continue;
                }
                const char *from = "\"\\/bfnrt", *to = "\"\\/\b\f\n\r\t", *p = e ? std::strchr(from, e) : nullptr;
                if(!p) return false;
                out += to[p - from];
            }
            return false;
        }
        bool hex(uint32_t &u) {
            for(int i = 0; i < 4; ++i, ++_at) {
                const char c = _at < _s.size() ? _s[_at] : 'x';
                if(!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
                u = u * 16 + static_cast<uint32_t>(c <= '9' ? c - '0' : (c | 32) - 'a' + 10);
            }
            return true;
        }
        bool value(std::string &out, int depth) {
            space();
            if(_at >= _s.size() || depth > 8) return false;
            out.clear();
            if(_s[_at] == '"') return string(out);
            if(_s[_at] == '{') return object(nullptr, depth + 1);
            if(_s[_at] == '[') {
                ++_at;
                if(take(']')) return true;
                std::string one;
                do if(!value(one, depth + 1)) return false;
                while(take(','));
                out.clear();
                return take(']');
            }
            for(const char *w : { "true", "false", "null" })
                if(_s.compare(_at, std::strlen(w), w) == 0) { out = w, _at += std::strlen(w); return true; }
            const size_t from = _at;
            if(_s[_at] == '-') ++_at;
            const auto digits = [&] { const size_t b = _at; while(_at < _s.size() && _s[_at] >= '0' && _s[_at] <= '9') ++_at; return _at > b; };
            const size_t first = _at;
            if(!digits() || (_s[first] == '0' && _at > first + 1)) return false;
            if(_at < _s.size() && _s[_at] == '.' && (++_at, !digits())) return false;
            if(_at < _s.size() && (_s[_at] | 32) == 'e') {
                if(++_at < _s.size() && (_s[_at] == '+' || _s[_at] == '-')) ++_at;
                if(!digits()) return false;
            }
            out = _s.substr(from, _at - from);
            return true;
        }
        bool object(std::map<std::string, std::string> *out, int depth) {
            if(!take('{')) return false;
            if(take('}')) return true;
            do {
                std::string key, v;
                if(!string(key) || !take(':') || !value(v, depth)) return false;
                if(out) (*out)[key] = v;
            } while(take(','));
            return take('}');
        }
        const std::string &_s;
        size_t _at = 0;
    };

    struct Part { std::string name; uint64_t offset = 0, size = 0; }; // an archive in a data file
    struct Mount { std::string path, container; uint64_t offset = 0, size = 0; int level = 0; }; // level: 0 not at all, 1 base, 2 above; container empty: a file
    struct Layer {
        std::string kind, path, sha, problem; // problem: why it does not count although it is there
        uint64_t size = 0;
        int64_t version = 0;
        bool off = false, known = true, active = false; // known: the user has agreed to it
        std::vector<Part> parts;
    };
    struct Offer { std::string status, url, sha, changelog; int64_t version = 0, app = 0; uint64_t size = 0; }; // status: offer none skipped needsapp invalid

    class Store {
    public:
        static constexpr uint64_t kStamp = 24, kLargest = uint64_t(1) << 30;
        struct Places {
            std::string game;         // the folder with the saves
            std::vector<std::string> user; // where patch.xp3 and patch.dat of the user can lie, the first one found counts
            std::string cache;        // folder of this app for things that can be made again
            std::string container;    // the data file; empty when the archives lie in the folder themselves
            uint64_t packagedAt = 0, packagedSize = 0; // the patch in the data file
            int64_t app = 0;          // version of this app
            std::string manifest;     // address of the manifest, for names in it that are no address
        };

        void open(const Places &places) {
            _p = places;
            _packaged = _p.packagedSize ? stamped(_p.container, _p.packagedAt, _p.packagedSize) : 0;
            const auto s = sizeOf(own());
            const int64_t there = s ? stamped(own(), 0, *s) : 0;
            _foreign = s && !there; // put there on purpose, such as the patch of a PC game: it takes the place of the packaged one, and nothing is offered
            _foreignSha = _foreign ? hashOf(own()) : std::string();
            load();
            if(there && there > number("current.version")) { // from a version of the app that knew no layers. It stays where it is.
                _state["current"] = "../patch3.xp3", _state["current.version"] = std::to_string(there), _state["current.size"] = std::to_string(*s);
                _state["current.sha"] = hashOf(own());
                save();
            }
            scan();
        }

        // Looks again for what is there. The highest layer first.
        const std::vector<Layer> &scan() {
            _layers.clear();
            Layer d;
            d.kind = "download", d.off = off("download");
            if(!_state["current"].empty()) {
                d.path = file(_state["current"]), d.version = number("current.version"), d.sha = _state["current.sha"], d.size = static_cast<uint64_t>(number("current.size"));
                const auto s = sizeOf(d.path);
                if(!s) d.problem = "gone";
                else if(*s != d.size || stamped(d.path, 0, *s) != d.version || !xp3(d.path, *s)) d.problem = "damaged";
                else if(_foreign) d.problem = "own patch3";
                else if(d.version <= _packaged) d.problem = "older than the data";
                d.active = d.problem.empty() && !d.off;
            }
            _layers.push_back(d);
            for(const char *kind : { "xp3", "dat" }) _layers.push_back(user(kind));
            Layer b;
            b.kind = "base", b.path = _p.container.empty() ? _p.game : _p.container, b.version = _packaged, b.active = true;
            b.size = _p.container.empty() ? 0 : sizeOf(_p.container).value_or(0);
            if(_foreign) b.problem = "own patch3";
            _layers.push_back(b);
            return _layers;
        }
        const std::vector<Layer> &layers() const { return _layers; }

        // What the engine is to do, the lowest first. packaged: where the patch of the data file is made readable.
        std::vector<Mount> plan() const {
            std::vector<Mount> out;
            const std::string mine = own();
            if(_foreign) out.push_back({ mine, "", 0, 0, 1 });
            else {
                const bool hidden = sizeOf(mine).has_value(); // a download of before lies at that name: it counts only as a layer
                if(hidden) out.push_back({ mine, "", 0, 0, 0 });
                if(_p.packagedSize) out.push_back({ hidden ? name(at(_p.game) / "update" / "base_patch3.xp3") : mine, _p.container, _p.packagedAt, _p.packagedSize, 1 });
            }
            for(auto l = _layers.rbegin(); l != _layers.rend(); ++l) {
                if(l->kind == "base") continue;
                if(!l->active) {
                    if(l->kind == "xp3" && !l->path.empty()) out.push_back({ l->path, "", 0, 0, 0 });
                    continue;
                }
                if(l->kind != "dat") out.push_back({ l->path, "", 0, 0, 2 });
                for(const auto &p : l->parts) out.push_back({ name(at(_p.game) / "update" / "dat" / at(p.name)), l->path, p.offset, p.size, 2 });
            }
            return out;
        }

        // Another one for every other set of patches: what is kept of the game's files belongs to one key.
        std::string key() const {
            Sha256 h;
            for(const auto &l : _layers)
                if(l.active) h.add(l.kind + ":" + (l.kind == "base" ? std::to_string(l.version) + "," + std::to_string(l.size) + (_foreign ? "," + _foreignSha : "") : l.sha) + "\n");
            return h.hex();
        }
        // The folder for such things. Those of other sets go.
        std::string cache() const {
            if(_p.cache.empty()) return {};
            const fs::path all = at(_p.cache) / "patches", now = all / key().substr(0, 16);
            std::error_code e;
            for(fs::directory_iterator i(all, e), end; !e && i != end; i.increment(e))
                if(i->path() != now) { std::error_code ignored; fs::remove_all(i->path(), ignored); }
            fs::create_directories(now, e);
            return name(now);
        }

        // ---- what the user decides
        void turn(const std::string &kind, bool on) {
            auto s = set("off");
            on ? (void)s.erase(kind) : (void)s.insert(kind);
            put("off", s), save(), scan();
        }
        void agree(const std::string &sha) {
            auto s = set("agreed");
            s.insert(sha);
            put("agreed", s), save(), scan();
        }
        void skip(int64_t version) { _state["skipped"] = std::to_string(version), save(); }
        bool canRestore() const {
            const auto i = _state.find("previous");
            return i != _state.end() && !i->second.empty() && sizeOf(file(i->second)) == std::optional<uint64_t>(static_cast<uint64_t>(number("previous.size")));
        }
        // The download before this one. The one that is left is not offered again.
        bool restore() {
            if(!canRestore()) return false;
            const int64_t left = number("current.version");
            for(const char *k : { "", ".version", ".size", ".sha" }) std::swap(_state[std::string("current") + k], _state[std::string("previous") + k]);
            if(left > number("current.version")) _state["skipped"] = std::to_string(left);
            const bool done = save();
            scan();
            return done;
        }

        // ---- updates
        Offer offer(const std::string &text) const {
            Offer o;
            o.status = "invalid";
            const auto j = Json::read(text);
            if(!j) return o;
            const auto get = [&](const char *k) { const auto i = j->find(k); return i == j->end() ? std::string() : i->second; };
            uint64_t version = 0, size = 0, app = 0;
            if(!whole(get("version"), version) || version < 1 || version > 0x7FFFFFFF || !whole(get("size"), size) || size < kStamp || size > kLargest) return o;
            const std::string least = get("min_app_version");
            if(!least.empty() && !whole(least, app)) return o;
            o.sha = get("sha256");
            for(auto &c : o.sha) if(c >= 'A' && c <= 'F') c = static_cast<char>(c | 32);
            if(o.sha.size() != 64 || o.sha.find_first_not_of("0123456789abcdef") != std::string::npos) return o;
            o.url = get("url");
            if(o.url.empty()) { // a file beside the manifest
                const std::string f = get("file");
                if(f.empty() || f.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-") != std::string::npos || f[0] == '.') return o;
                o.url = _p.manifest.substr(0, _p.manifest.rfind('/') + 1) + f;
            }
            if(o.url.compare(0, 8, "https://") != 0 || o.url.size() > 2048 || o.url.find_first_of(" \t\r\n\"<>\\") != std::string::npos ||
               o.url.find('/', 8) == std::string::npos || o.url.find('/', 8) == 8 || o.url.substr(8, o.url.find('/', 8) - 8).find('@') != std::string::npos) return o;
            o.version = static_cast<int64_t>(version), o.size = size, o.app = static_cast<int64_t>(app), o.changelog = get("changelog");
            if(size_t n = 4000; o.changelog.size() > n) { // not through the middle of a letter
                while((static_cast<unsigned char>(o.changelog[n]) & 0xC0) == 0x80) --n;
                o.changelog.resize(n);
            }
            const int64_t have = std::max(_packaged, usable() ? number("current.version") : 0);
            o.status = _foreign || o.version <= have ? "none" : o.version == number("skipped") ? "skipped" : o.app > _p.app ? "needsapp" : "offer";
            return o;
        }
        std::string partial() const { return name(at(_p.game) / "update" / "download.part"); }
        // Where to go on: a download that was broken off goes on when it is the same file.
        uint64_t begin(const Offer &o) {
            std::error_code e;
            fs::create_directories(at(_p.game) / "update", e);
            const auto s = sizeOf(partial());
            if(_state["part"] != o.sha || (s && *s > o.size)) fs::remove(at(partial()), e);
            _state["part"] = o.sha;
            if(!save()) return 0;
            return sizeOf(partial()).value_or(0);
        }
        // Only a whole and right file takes the place of the one before, which is kept. Empty when that is done, else why not.
        std::string finish(const Offer &o) {
            const std::string part = partial();
            const auto s = sizeOf(part);
            if(!s || *s < o.size) return "incomplete"; // the next try goes on
            std::string wrong = *s != o.size ? "size" : hashOf(part) != o.sha ? "hash" : stamped(part, 0, *s) != o.version ? "version" : !xp3(part, *s) ? "archive" : "";
            std::error_code e;
            if(!wrong.empty()) {
                fs::remove(at(part), e);
                return wrong;
            }
            const std::string own = "patch3_" + std::to_string(o.version) + ".xp3";
            return adopt(part, own, o.version, o.size, o.sha) ? "" : "storage";
        }
        // A newer published patch that the user has put into one of these folders by hand: a copy of it is used.
        bool adopt(const std::vector<std::string> &folders) {
            if(_foreign) return false;
            std::string best;
            int64_t version = std::max(_packaged, usable() ? number("current.version") : 0);
            for(const auto &f : folders) {
                std::error_code e;
                for(fs::directory_iterator i(at(f), e), end; !e && i != end; i.increment(e)) {
                    std::string n = i->path().filename().u8string();
                    for(auto &c : n) if(c >= 'A' && c <= 'Z') c = static_cast<char>(c | 32);
                    if(n.compare(0, 6, "patch3") != 0 || n.size() < 10 || n.compare(n.size() - 4, 4, ".xp3") != 0 || (n.size() > 10 && !std::strchr(" _(-", n[6]))) continue; // browsers number the copies
                    const std::string p = name(i->path());
                    const auto s = sizeOf(p);
                    const int64_t v = s ? stamped(p, 0, *s) : 0;
                    if(v > version && v != number("skipped") && xp3(p, *s)) version = v, best = p;
                }
            }
            if(best.empty()) return false;
            std::error_code e;
            fs::create_directories(at(_p.game) / "update", e);
            const std::string copy = name(at(_p.game) / "update" / "copy.part");
            const auto s = sizeOf(best);
            if(!fs::copy_file(at(best), at(copy), fs::copy_options::overwrite_existing, e) || e || sizeOf(copy) != s) { fs::remove(at(copy), e); return false; }
            return adopt(copy, "patch3_" + std::to_string(version) + ".xp3", version, *s, hashOf(copy));
        }

        std::string status() const {
            std::string s = "{\"key\":\"" + key() + "\",\"restore\":" + (canRestore() ? "true" : "false") + ",\"previous\":" + std::to_string(number("previous.version")) + ",\"skipped\":" + std::to_string(number("skipped")) + ",\"layers\":[";
            for(size_t i = 0; i < _layers.size(); ++i) {
                const auto &l = _layers[i];
                s += std::string(i ? "," : "") + "{\"kind\":" + Json::quoted(l.kind) + ",\"there\":" + (l.path.empty() ? "false" : "true") + ",\"path\":" + Json::quoted(l.path) + ",\"size\":" + std::to_string(l.size) + ",\"version\":" +
                    std::to_string(l.version) + ",\"sha256\":" + Json::quoted(l.sha) + ",\"problem\":" + Json::quoted(l.problem) + ",\"off\":" + (l.off ? "true" : "false") + ",\"agreed\":" + (l.known ? "true" : "false") + ",\"active\":" + (l.active ? "true" : "false") + "}";
            }
            return s + "]}";
        }

        // "MTSUPAT1", u32 version, u32 zero, u64 size with the stamp, at the end of every published patch (mobile/asset_pack/release_patch.py); 0 without
        static int64_t stamped(const std::string &path, uint64_t offset, uint64_t size) {
            uint8_t b[kStamp];
            if(size < kStamp || !bytes(path, offset + size - kStamp, b, kStamp) || std::memcmp(b, "MTSUPAT1", 8) != 0 || little(b + 16, 8) != size) return 0;
            const uint64_t v = little(b + 8, 4);
            return v <= 0x7FFFFFFF ? static_cast<int64_t>(v) : 0;
        }
        // Whether the index of an archive lies whole in the file
        static bool xp3(const std::string &path, uint64_t size) {
            uint8_t b[19];
            if(size < 19 || !bytes(path, 0, b, 19) || std::memcmp(b, "XP3\r\n \n\x1a\x8b\x67\x01", 11) != 0) return false;
            uint64_t p = little(b + 11, 8);
            for(int i = 0; i < 4; ++i) {
                if(p < 19 || p > size || size - p < 17 || !bytes(path, p, b, 17)) return false;
                const uint64_t n = little(b + 1, 8);
                if((b[0] & 0x80) == 0) return (b[0] & 7) == 0 ? n <= size - p - 9 : (b[0] & 7) == 1 && n <= size - p - 17;
                p = little(b + 9, 8); // an index further on
            }
            return false;
        }
        // The archives in a data file (mobile/asset_pack/build_data.py), nothing when any of them is not whole
        static std::vector<Part> parts(const std::string &path, uint64_t size) {
            uint8_t head[12];
            if(size < 12 || !bytes(path, 0, head, 12) || std::memcmp(head, "MTSUDAT1", 8) != 0) return {};
            const uint64_t n = little(head + 8, 4);
            if(n < 1 || n > 65536 || n > size - 12) return {};
            std::vector<uint8_t> index(n);
            if(!bytes(path, 12, index.data(), n)) return {};
            std::vector<Part> out;
            for(size_t i = 0; i < n;) {
                if(n - i < 2) return {};
                const size_t k = static_cast<size_t>(little(index.data() + i, 2));
                if(k == 0 || k > 200 || n - i - 2 < k + 16) return {};
                Part p{ std::string(reinterpret_cast<const char *>(index.data()) + i + 2, k), little(index.data() + i + 2 + k, 8), little(index.data() + i + 10 + k, 8) };
                if(p.offset > size || p.size > size - p.offset || p.name.find_first_of("/\\:>") != std::string::npos || p.name[0] == '.') return {};
                out.push_back(p), i += 18 + k;
            }
            return out;
        }
        static std::string hashOf(const std::string &path) {
            std::ifstream f(at(path), std::ios::binary);
            if(!f) return {};
            Sha256 h;
            std::vector<char> b(1 << 18);
            while(f.read(b.data(), static_cast<std::streamsize>(b.size())), f.gcount() > 0) h.add(b.data(), static_cast<size_t>(f.gcount()));
            return f.bad() ? std::string() : h.hex();
        }

    private:
        static uint64_t little(const uint8_t *b, int n) { uint64_t v = 0; while(n--) v = v << 8 | b[n]; return v; }
        static bool bytes(const std::string &path, uint64_t offset, uint8_t *to, size_t n) {
            std::ifstream f(at(path), std::ios::binary);
            return f && f.seekg(static_cast<std::streamoff>(offset)) && f.read(reinterpret_cast<char *>(to), static_cast<std::streamsize>(n)) && f.gcount() == static_cast<std::streamsize>(n);
        }
        static std::optional<uint64_t> sizeOf(const std::string &path) {
            std::error_code e;
            if(!fs::is_regular_file(at(path), e) || e) return std::nullopt;
            const auto n = fs::file_size(at(path), e);
            return e ? std::nullopt : std::optional<uint64_t>(n);
        }
        static bool whole(const std::string &s, uint64_t &v) {
            if(s.empty() || s.size() > 15 || s.find_first_not_of("0123456789") != std::string::npos) return false;
            v = std::stoull(s);
            return true;
        }
        std::string own() const { return name(at(_p.game) / "patch3.xp3"); }
        std::string file(const std::string &n) const { return n == "../patch3.xp3" ? own() : name(at(_p.game) / "update" / at(n)); }
        int64_t number(const std::string &k) const {
            const auto i = _state.find(k);
            uint64_t v = 0;
            return i != _state.end() && whole(i->second, v) ? static_cast<int64_t>(v) : 0;
        }
        bool usable() const { return !_layers.empty() && !_layers[0].path.empty() && (_layers[0].problem.empty() || _layers[0].problem == "older than the data"); }
        std::set<std::string> set(const std::string &k) const {
            std::set<std::string> out;
            const auto i = _state.find(k);
            std::istringstream s(i == _state.end() ? std::string() : i->second);
            for(std::string w; s >> w;) out.insert(w);
            return out;
        }
        void put(const std::string &k, const std::set<std::string> &s) {
            std::string t;
            for(const auto &w : s) t += (t.empty() ? "" : " ") + w;
            _state[k] = t;
        }
        bool off(const std::string &kind) const { return set("off").count(kind) != 0; }

        Layer user(const std::string &kind) {
            Layer l;
            l.kind = kind, l.off = off(kind);
            for(const auto &f : _p.user) {
                const std::string p = name(at(f) / ("patch." + kind));
                if(p == _p.container) continue;
                if(const auto s = sizeOf(p)) { l.path = p, l.size = *s; break; }
            }
            if(l.path.empty()) return l;
            if(kind == "dat") l.parts = parts(l.path, l.size);
            if(kind == "dat" ? l.parts.empty() : !xp3(l.path, l.size)) {
                l.problem = "damaged", l.parts.clear();
                return l;
            }
            for(const auto &p : l.parts) {
                uint8_t b[11];
                if(p.size < 19 || !bytes(l.path, p.offset, b, 11) || std::memcmp(b, "XP3\r\n \n\x1a\x8b\x67\x01", 11) != 0) { l.problem = "damaged", l.parts.clear(); return l; }
            }
            // reading a large file takes seconds: once for each size and time
            std::error_code e;
            const auto t = fs::last_write_time(at(l.path), e).time_since_epoch().count();
            const std::string mark = std::to_string(l.size) + "/" + std::to_string(static_cast<long long>(t));
            if(_state["mark." + kind] != mark || _state["sha." + kind].empty()) _state["sha." + kind] = hashOf(l.path), _state["mark." + kind] = mark, save();
            l.sha = _state["sha." + kind];
            l.version = kind == "xp3" ? stamped(l.path, 0, l.size) : 0;
            l.known = set("agreed").count(l.sha) != 0;
            l.active = !l.off && l.known && !l.sha.empty();
            return l;
        }
        bool adopt(const std::string &from, const std::string &as, int64_t version, uint64_t size, const std::string &sha) {
            std::error_code e;
            if(sha.empty()) return false;
            fs::rename(at(from), at(file(as)), e);
            if(e) return false;
            const std::string older = _state["previous"];
            if(_state["current"] != as)
                for(const char *k : { "", ".version", ".size", ".sha" }) _state[std::string("previous") + k] = _state[std::string("current") + k];
            _state["current"] = as, _state["current.version"] = std::to_string(version), _state["current.size"] = std::to_string(size), _state["current.sha"] = sha;
            _state.erase("part");
            if(!save()) { load(), scan(); return false; }
            if(!older.empty() && older != "../patch3.xp3" && older != _state["previous"] && older != as) fs::remove(at(file(older)), e);
            scan();
            return true;
        }
        std::string stateFile() const { return name(at(_p.game) / "update" / "state.txt"); }
        void load() {
            _state.clear();
            std::ifstream f(at(stateFile()), std::ios::binary);
            for(std::string l; std::getline(f, l);)
                if(const size_t i = l.find('='); i != std::string::npos) _state[l.substr(0, i)] = l.substr(i + 1);
            for(const char *k : { "current", "previous" }) { // only names that this has given
                const std::string &n = _state[k];
                if(n != "../patch3.xp3" && !(n.compare(0, 7, "patch3_") == 0 && n.find_first_of("/\\:") == std::string::npos)) _state[k].clear();
            }
        }
        bool save() {
            std::error_code e;
            fs::create_directories(at(_p.game) / "update", e);
            const fs::path to = at(stateFile()), part = at(stateFile() + ".new");
            {
                std::ofstream f(part, std::ios::binary | std::ios::trunc);
                for(const auto &[k, v] : _state) if(!v.empty()) f << k << '=' << v << '\n';
                f.flush();
                if(!f) return false;
            }
            fs::rename(part, to, e);
            return !e;
        }

        Places _p;
        int64_t _packaged = 0;
        bool _foreign = false;
        std::string _foreignSha;
        std::vector<Layer> _layers;
        std::map<std::string, std::string> _state;
    };

    // One way in for both hosts: a word, what goes with it (texts in lines), and an answer in JSON.
    class Commands {
    public:
        static Commands &shared() { static Commands c; return c; }
        std::string run(const std::string &command, const std::string &given) {
            const std::lock_guard<std::mutex> lock(_mutex);
            std::vector<std::string> a;
            std::istringstream s(given);
            for(std::string l; std::getline(s, l);) a.push_back(l);
            const auto arg = [&](size_t i) { return i < a.size() ? a[i] : std::string(); };
            const auto num = [&](size_t i) { return static_cast<uint64_t>(std::strtoull(arg(i).c_str(), nullptr, 10)); };
            if(command == "open") { // game, cache, data file, where its patch begins, how large, version of the app, manifest, folders of the user...
                Store::Places p{ arg(0), {}, arg(1), arg(2), num(3), num(4), static_cast<int64_t>(num(5)), arg(6) };
                for(size_t i = 7; i < a.size(); ++i) if(!a[i].empty()) p.user.push_back(a[i]);
                _store.open(p), _open = true;
            } else if(!_open) return "{\"error\":\"not open\"}";
            else if(command == "scan") _store.scan();
            else if(command == "on" || command == "off") _store.turn(arg(0), command == "on");
            else if(command == "agree") _store.agree(arg(0));
            else if(command == "skip") _store.skip(static_cast<int64_t>(num(0)));
            else if(command == "restore") _store.restore();
            else if(command == "adopt") return _store.adopt(a) ? "{\"done\":true}" : "{\"done\":false}";
            else if(command == "offer") {
                _offer = _store.offer(given);
                return "{\"status\":" + Json::quoted(_offer.status) + ",\"version\":" + std::to_string(_offer.version) + ",\"size\":" + std::to_string(_offer.size) + ",\"url\":" + Json::quoted(_offer.url) + ",\"changelog\":" + Json::quoted(_offer.changelog) + "}";
            } else if(command == "begin") {
                if(_offer.status != "offer") return "{\"error\":\"no offer\"}";
                const uint64_t from = _store.begin(_offer);
                return "{\"from\":" + std::to_string(from) + ",\"path\":" + Json::quoted(_store.partial()) + "}";
            } else if(command == "finish") {
                const std::string wrong = _offer.status == "offer" ? _store.finish(_offer) : "no offer";
                return "{\"error\":" + Json::quoted(wrong) + "}";
            }
            return _store.status();
        }
        std::vector<Mount> plan() { const std::lock_guard<std::mutex> lock(_mutex); return _open ? _store.plan() : std::vector<Mount>(); }
        std::string cache() { const std::lock_guard<std::mutex> lock(_mutex); return _open ? _store.cache() : std::string(); }

    private:
        std::mutex _mutex;
        Store _store;
        Offer _offer;
        bool _open = false;
    };
} // namespace patches
