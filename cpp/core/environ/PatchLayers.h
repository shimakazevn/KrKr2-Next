// Which patches lie over the game data, and how the translation is kept up to date. For Android and iOS alike; the hosts only fetch and ask.
//
// Layers, the highest first. The same path inside: the higher one wins, whatever the archives are called.
//   download   the published patch: signed, sealed (PatchCrypto.h), opened only into the private folder of the app
//   xp3        patch.xp3 of the user, beside the data file, or in the folder of the app
//   dat        patch.dat of the user, archives in one file as the game data itself
//   patch3     patch3.xp3 in the folder of the game, put there by hand or by an app of before; else, once agreed to, that beside the data file
//   emote4k    only on a desktop: patch_emote4k.xp3 of the user, larger pictures. Below every translation, above the packages that scripts add
//              (patch_append*.xp3). On when it is there, unless it was turned off
//   base       the game data with the patch that came in it
// Nothing of the user is ever written to, moved or deleted. A layer that is off or not right shows what lies below it.
//
// What is chosen stands in state.txt in the private folder, which is always replaced as a whole. A new patch is written beside the old one and
// only the state says which one counts, so that an end in the middle leaves the old one in use. A patch that does not come up is given up again:
// the start after "starting" without "running" goes back to the one before.
#pragma once
#include <algorithm>
#include <cstdint>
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
#include "PatchConfig.h"
#include "DataFolder.h"
#include "PatchCrypto.h"

namespace patches {
    namespace fs = std::filesystem;
    inline fs::path at(const std::string &utf8) { return fs::u8path(utf8); }
    inline std::string name(const fs::path &p) { return p.generic_u8string(); }

    struct Part { std::string name; uint64_t offset = 0, size = 0; }; // an archive in a data file
    struct Mount { std::string path, container; uint64_t offset = 0, size = 0; int level = 0; }; // level: 0 not at all, 1 base, 2 above; container empty: a file
    struct Layer {
        std::string kind, path, sha, problem; // problem: why it does not count although it is there
        uint64_t size = 0;
        std::string version; // 1.2.3 of a download, the number in the stamp of an older one
        bool off = false, known = true, active = false; // known: the user has agreed to it
        std::vector<Part> parts;
    };
    struct Offer { // status: offer none skipped needsapp otherdata old invalid unsigned channel
        std::string status, version, url, sha, plainSha, changelog, published, key;
        int64_t app = 0;
        uint64_t size = 0, plain = 0;
    };

    // 1.2.3, each below 10000, as one number; 0 when it is none
    inline int64_t versionNumber(const std::string &s) {
        int64_t v = 0, n = 0;
        int dots = 0, digits = 0;
        for(const char c : s) {
            if(c == '.') {
                if(!digits || ++dots > 2) return 0;
                v = v * 10000 + n, n = 0, digits = 0;
            } else if(c < '0' || c > '9' || ++digits > 4 || (digits > 1 && n == 0)) return 0;
            else n = n * 10 + (c - '0');
        }
        return dots == 2 && digits ? v * 10000 + n : 0;
    }

    class Store {
    public:
        static constexpr uint64_t kStamp = 24, kLargest = uint64_t(1) << 30;
        struct Places {
            std::string game;         // the folder with the saves
            std::string own;          // folder that only this app can read, for downloads and the state
            std::vector<std::string> user; // where patch.xp3 and patch.dat of the user can lie, the first one found counts
            std::string cache;        // folder of this app for things that can be made again
            std::string container;    // the data file; empty when the archives lie in the folder themselves
            uint64_t packagedAt = 0, packagedSize = 0; // the patch in the data file
            int64_t app = 0;          // version of this app
            bool desktop = false;     // see Desktop below: folders of Windows, whose names can have large letters, and the 4K patch
            bool trusted = false;     // whoever put a patch there meant it: a console, where nobody can be asked
            std::string layers = {};  // where archives inside of a file seem to lie; below the folder of the game when empty
        };

        void open(const Places &places) {
            _p = places;
            _packaged = _p.packagedSize ? stamped(_p.container, _p.packagedAt, _p.packagedSize) : 0;
            load();
            for(fs::directory_iterator i(at(_p.own), _e), end; !_e && i != end; i.increment(_e)) { // of before; not while a game that has them open runs
                const std::string n = i->path().filename().u8string();
                if(n.compare(0, 6, "patch_") == 0 && n != _state["current"] && n != _state["previous"]) { std::error_code ignored; fs::remove(i->path(), ignored); }
            }
            _e.clear();
            identify();
            if(_state["starting"] == "2" && !_state["current"].empty()) { // twice begun and never come up
                const std::string bad = _state["current.version"];
                if(!restore()) drop();
                _state["skipped"] = bad, _state["gaveup"] = bad;
                _state.erase("starting");
                save();
            }
            scan();
        }
        // The host tells when the game begins to load and when it has come up. Only a patch that is new is watched.
        void starting() {
            if(_layers.empty() || !_layers[0].active || _state["proven"] == _state["current.version"]) return;
            _state["starting"] = _state["starting"] == "1" ? "2" : "1", save();
        }
        void running() {
            if(_state["starting"].empty()) return;
            _state.erase("starting"), _state["proven"] = _state["current.version"], save();
        }

        // Looks again for what is there. The highest layer first.
        const std::vector<Layer> &scan() {
            _layers.clear();
            Layer d;
            d.kind = "download", d.off = off("download");
            if(!_state["current"].empty()) {
                d.path = file(_state["current"]), d.version = _state["current.version"], d.sha = _state["current.sha"], d.size = static_cast<uint64_t>(number("current.size"));
                const auto s = sizeOf(d.path);
                if(!s) d.problem = "gone";
                else if(*s != d.size || !xp3(d.path, *s)) d.problem = "damaged";
                else if(_state["current.edition"] != _edition) d.problem = "other data";
                d.active = d.problem.empty() && !d.off;
            }
            _layers.push_back(d);
            for(const char *kind : { "xp3", "dat" }) _layers.push_back(user(kind));
            Layer o;
            o.kind = "patch3", o.off = off("patch3");
            const bool inGame = sizeOf(mine()).has_value();
            std::string found = mine();
            for(size_t i = 0; !inGame && i < _p.user.size(); ++i) {
                found = there(_p.user[i], "patch3.xp3");
                if(sizeOf(found)) break;
            }
            if(const auto s = sizeOf(found)) {
                o.path = found, o.size = *s;
                const int64_t v = stamped(o.path, 0, *s);
                if(v) o.version = std::to_string(v);
                if(!xp3(o.path, *s)) o.problem = "damaged";
                else if(v && v <= _packaged) o.problem = "older than the data";
                else o.sha = sum("patch3", o.path, o.size);
                // Beside the data file it was never used before: it can hold scripts, or an older translation than the data has. So it is asked for.
                // On a desktop the user puts it there by hand, whatever the game is started from.
                o.known = inGame || _p.desktop || _p.trusted || set("agreed").count(o.sha) != 0;
                o.active = o.problem.empty() && !o.off && o.known;
            }
            _layers.push_back(o);
            if(_p.desktop) _layers.push_back(large());
            Layer b;
            b.kind = "base", b.path = _p.container.empty() ? _p.game : _p.container, b.version = _packaged ? std::to_string(_packaged) : "", b.active = true;
            b.size = _p.container.empty() ? 0 : sizeOf(_p.container).value_or(0);
            b.sha = _edition;
            _layers.push_back(b);
            return _layers;
        }
        const std::vector<Layer> &layers() const { return _layers; }

        // What the engine is to do, the lowest first. packaged: where the patch of the data file is made readable.
        std::vector<Mount> plan() const {
            std::vector<Mount> out;
            const std::string there = mine();
            const Layer *o = layer("patch3");
            const bool real = o && o->path == there; // the file of the user has the name that the patch in the data has, too: that one gets another one
            if(const Layer *l = layer("emote4k"); l && !l->path.empty()) out.push_back({ l->path, "", 0, 0, l->active ? 1 : 0 }); // the lowest of all
            if(_p.packagedSize) out.push_back({ real ? inside("base_patch3.xp3") : there, _p.container, _p.packagedAt, _p.packagedSize, 1 });
            if(real || (o && o->active)) out.push_back({ o->path, "", 0, 0, o->active ? 1 : 0 });
            for(auto l = _layers.rbegin(); l != _layers.rend(); ++l) {
                if(l->kind == "base" || l->kind == "patch3" || l->kind == "emote4k") continue;
                if(!l->active) {
                    if(l->kind == "xp3" && !l->path.empty()) out.push_back({ l->path, "", 0, 0, 0 });
                    continue;
                }
                if(l->kind != "dat") out.push_back({ l->path, "", 0, 0, 2 });
                for(const auto &p : l->parts) out.push_back({ inside("dat/" + p.name), l->path, p.offset, p.size, 2 });
            }
            return out;
        }

        // Another one for every other set of patches: what is kept of the game's files belongs to one key.
        std::string key() const {
            Sha256 h;
            for(const auto &l : _layers)
                if(l.active) h.add(l.kind + ":" + (l.kind == "base" ? l.version + "," + std::to_string(l.size) + "," + l.sha : l.sha) + "\n");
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
        void skip(const std::string &version) { _state["skipped"] = version, save(); }
        bool canRestore() const {
            const auto i = _state.find("previous");
            return i != _state.end() && !i->second.empty() && sizeOf(file(i->second)) == std::optional<uint64_t>(static_cast<uint64_t>(number("previous.size")));
        }
        // The download before this one. The one that is left is not offered again.
        bool restore() {
            if(!canRestore()) return false;
            const std::string left = text("current.version");
            for(const char *k : kFields) std::swap(_state[std::string("current") + k], _state[std::string("previous") + k]);
            if(versionNumber(left) > versionNumber(text("current.version"))) _state["skipped"] = left;
            _state.erase("starting");
            const bool done = save();
            scan();
            return done;
        }

        // ---- updates
        // envelope: what the server has sent. Nothing of it counts before the signature is right.
        Offer offer(const std::string &envelope) {
            Offer o;
            const auto inside = signedText(envelope, Config::signers());
            o.status = inside ? "invalid" : "unsigned";
            const auto j = inside ? Json::read(*inside) : std::nullopt;
            if(!j) return o;
            const auto get = [&](const char *k) { const auto i = j->find(k); return i == j->end() ? std::string() : i->second; };
            uint64_t app = 0, published = 0;
            o.version = get("version");
            const int64_t version = versionNumber(o.version);
            if(!version || !whole(get("size"), o.size) || !whole(get("plainSize"), o.plain) || !whole(get("publishedAt"), published) || !o.plain || o.plain > kLargest) return o;
            if(o.size <= o.plain || o.size > kLargest + (kLargest >> 6) + kHead + kTag) return o;
            const std::string least = get("minAppVersion");
            if(!least.empty() && !whole(least, app)) return o;
            o.sha = get("sha256"), o.plainSha = get("plainSha256"), o.url = get("url"), o.published = get("publishedAt"), o.app = static_cast<int64_t>(app);
            for(const auto *s : { &o.sha, &o.plainSha }) if(s->size() != 64 || s->find_first_not_of("0123456789abcdef") != std::string::npos) return o;
            if(get("asset") != "MaitetsuPatch-v" + o.version + ".xp3.enc" || !address(o.url)) return o;
            o.changelog = get("changelog");
            if(size_t n = 4000; o.changelog.size() > n) { // not through the middle of a letter
                while((static_cast<unsigned char>(o.changelog[n]) & 0xC0) == 0x80) --n;
                o.changelog.resize(n);
            }
            if(get("channel") != Config::channel()) { o.status = "channel"; return o; }
            // An answer of before, sent again: neither its time nor its version may go back.
            uint64_t last = 0;
            whole(text("published"), last);
            if(published < last || version < versionNumber(text("highest"))) { o.status = "old"; return o; }
            if(published > last) _state["published"] = o.published, save();
            // "edition:wrapped key" for each edition of the data that it is for
            std::istringstream editions(get("editions"));
            for(std::string e; editions >> e;)
                if(_edition.size() == 16 && e.compare(0, 17, _edition + ":") == 0) o.key = e.substr(17);
            const std::string keyId = get("keyId");
            const auto secret = Config::secrets().find(keyId);
            if(o.key.empty() || secret == Config::secrets().end()) { o.status = "otherdata"; return o; }
            const auto key = unwrap(o.key, wrappingKey(secret->second, _fingerprint, keyId), o.version + "|" + _edition);
            if(!key) return o;
            _key = *key;
            const auto *d = layer("download");
            const int64_t have = d && (d->problem.empty()) && !d->path.empty() ? versionNumber(d->version) : 0;
            o.status = version <= have ? "none" : o.version == text("skipped") ? "skipped" : o.app > _p.app ? "needsapp" : "offer";
            return o;
        }
        std::string partial() const { return name(at(_p.own) / "download.part"); }
        // Where to go on: a download that was broken off goes on when it is the same file.
        uint64_t begin(const Offer &o) {
            std::error_code e;
            fs::create_directories(at(_p.own), e);
            const auto s = sizeOf(partial());
            if(_state["part"] != o.sha || (s && *s > o.size)) fs::remove(at(partial()), e);
            _state["part"] = o.sha;
            if(!save()) return 0;
            return sizeOf(partial()).value_or(0);
        }
        // Only a whole and right file is opened, and only what comes out right takes the place of the one before, which is kept. It counts from the
        // next start of the game. Empty when that is done, else why not; whatever goes wrong, the state stays as it is.
        std::string finish(const Offer &o) {
            const std::string part = partial(), plain = name(at(_p.own) / "opened.part");
            const auto s = sizeOf(part);
            if(!s || *s < o.size) return "incomplete"; // the next try goes on
            std::error_code e;
            std::string wrong = *s != o.size ? "size" : hashOf(part) != o.sha ? "hash" : unseal(part, plain, o);
            if(wrong.empty() && !xp3(plain, o.plain)) wrong = "archive";
            if(!wrong.empty()) {
                if(wrong != "storage") fs::remove(at(part), e);
                fs::remove(at(plain), e);
                return wrong;
            }
            const std::string as = "patch_" + o.version + ".xp3";
            replace(at(plain), at(file(as)), e);
            if(e) return "storage";
            if(_state["current"] != as)
                for(const char *k : kFields) _state[std::string("previous") + k] = _state[std::string("current") + k];
            _state["current"] = as, _state["current.version"] = o.version, _state["current.size"] = std::to_string(o.plain), _state["current.sha"] = o.plainSha, _state["current.edition"] = _edition;
            _state["highest"] = o.version;
            for(const char *k : { "part", "starting", "gaveup" }) _state.erase(k);
            if(!save()) { load(), scan(); return "storage"; }
            fs::remove(at(part), e);
            scan();
            return "";
        }

        std::string status() const {
            std::string s = "{\"key\":\"" + key() + "\",\"restore\":" + (canRestore() ? "true" : "false") + ",\"previous\":" + Json::quoted(text("previous.version")) + ",\"skipped\":" + Json::quoted(text("skipped")) +
                ",\"gaveup\":" + Json::quoted(text("gaveup")) + ",\"edition\":" + Json::quoted(_edition) + ",\"layers\":[";
            for(size_t i = 0; i < _layers.size(); ++i) {
                const auto &l = _layers[i];
                s += std::string(i ? "," : "") + "{\"kind\":" + Json::quoted(l.kind) + ",\"there\":" + (l.path.empty() ? "false" : "true") + ",\"path\":" + Json::quoted(l.path) + ",\"size\":" + std::to_string(l.size) + ",\"version\":" +
                    Json::quoted(l.version) + ",\"sha256\":" + Json::quoted(l.kind == "base" ? "" : l.sha) + ",\"problem\":" + Json::quoted(l.problem) + ",\"off\":" + (l.off ? "true" : "false") + ",\"agreed\":" + (l.known ? "true" : "false") + ",\"active\":" + (l.active ? "true" : "false") + "}";
            }
            return s + "]}";
        }

        // "MTSUPAT1", u32 version, u32 zero, u64 size with the stamp, at the end of the patch that comes in the data (mobile/asset_pack/release_patch.py); 0 without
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

        // What tells one edition of the game data from another, without reading gigabytes: of each archive but the patch its name, its size and three
        // pieces of 64 KiB. archives: name, file, where in it, size.
        struct Archive { std::string name, path; uint64_t offset = 0, size = 0; };
        static Key fingerprint(std::vector<Archive> archives) {
            std::sort(archives.begin(), archives.end(), [](const auto &a, const auto &b) { return a.name < b.name; });
            Sha256 h;
            h.add("maitetsu data 1\n");
            constexpr uint64_t n = 65536;
            std::vector<uint8_t> b(n);
            for(const auto &a : archives) {
                h.add(a.name + "|" + std::to_string(a.size) + "\n");
                for(const uint64_t from : { uint64_t(0), a.size / 2, a.size > n ? a.size - n : 0 }) {
                    const auto k = static_cast<size_t>(std::min<uint64_t>(n, a.size - from));
                    if(k && bytes(a.path, a.offset + from, b.data(), k)) h.add(b.data(), k);
                }
            }
            return h.bytes();
        }
        // desktop: the 4K patch is no part of the game data either, and names can have large letters.
        static std::vector<Archive> archivesOf(const std::string &container, const std::string &folder, bool desktop = false) {
            std::vector<Archive> out;
            const auto plain = [&](const std::string &n) { return !(desktop && n == kLarge) && n != "patch3.xp3" && n != "patch.xp3" && n.size() > 4 && n.compare(n.size() - 4, 4, ".xp3") == 0; };
            if(!container.empty()) {
                for(const auto &p : parts(container, sizeOf(container).value_or(0))) if(plain(p.name)) out.push_back({ p.name, container, p.offset, p.size });
                return out;
            }
            std::error_code e;
            for(fs::directory_iterator i(at(folder), e), end; !e && i != end; i.increment(e)) {
                const std::string f = i->path().filename().u8string(), n = desktop ? DataFolder::lower(f) : f, p = name(i->path());
                if(const auto s = plain(n) ? sizeOf(p) : std::nullopt) out.push_back({ n, p, 0, *s });
            }
            return out;
        }

    private:
        friend struct Desktop;
        // Over a file that is there. The SD card of a Switch only gives a name that is free; between the two steps the new file
        // is there under its other name, and load() takes that one.
        static void replace(const fs::path &from, const fs::path &to, std::error_code &e) {
#if defined(KRKR_TEST_NO_REPLACE)
            if(fs::exists(to)) e = std::make_error_code(std::errc::file_exists);
            else
#endif
            fs::rename(from, to, e);
#if defined(KRKR_SWITCH) || defined(KRKR_TEST_NO_REPLACE)
            if(e && fs::exists(to)) {
                std::error_code gone;
                if(fs::remove(to, gone)) fs::rename(from, to, e);
            }
#endif
        }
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
        static constexpr const char *kFields[] = { "", ".version", ".size", ".sha", ".edition" };
        static constexpr const char *kLarge = "patch_emote4k.xp3";
        std::string mine() const { return there(_p.game, "patch3.xp3"); }
        // The engine asks for names in small letters; these are only names, there is no such file.
        std::string inside(const std::string &n) const { return !_p.layers.empty() ? name(at(_p.layers) / at(DataFolder::lower(n))) : name(at(_p.game) / ".layers" / at(n)); }
        std::string there(const std::string &folder, const std::string &file) const { return _p.desktop ? find(folder, file) : name(at(folder) / file); }
        // file, in small letters, as it is really called
        static std::string find(const std::string &folder, const std::string &file) {
            const std::string plain = name(at(folder) / file);
            std::error_code e;
            if(fs::exists(at(plain), e)) return plain;
            for(fs::directory_iterator i(at(folder), e), end; !e && i != end; i.increment(e))
                if(DataFolder::lower(i->path().filename().u8string()) == file) return name(i->path());
            return plain;
        }
        // Tens of gigabytes: told apart by its size and three pieces, never read as a whole.
        Layer large() const {
            Layer l;
            l.kind = "emote4k", l.off = off(l.kind);
            std::vector<std::string> folders{ _p.game };
            folders.insert(folders.end(), _p.user.begin(), _p.user.end());
            for(const auto &f : folders) {
                const std::string p = there(f, kLarge);
                if(const auto s = sizeOf(p)) { l.path = p, l.size = *s; break; }
            }
            if(l.path.empty()) return l;
            if(!xp3(l.path, l.size)) { l.problem = "damaged"; return l; }
            l.sha = digits(fingerprint({ { kLarge, l.path, 0, l.size } }));
            l.active = !l.off;
            return l;
        }
        static std::string digits(const Key &k) {
            std::string s;
            for(const uint8_t b : k) s += "0123456789abcdef"[b >> 4], s += "0123456789abcdef"[b & 15];
            return s;
        }
        std::string file(const std::string &n) const { return name(at(_p.own) / at(n)); }
        std::string text(const std::string &k) const { const auto i = _state.find(k); return i == _state.end() ? std::string() : i->second; }
        const Layer *layer(const char *kind) const {
            for(const auto &l : _layers) if(l.kind == kind) return &l;
            return nullptr;
        }
        static bool address(const std::string &u) { // https, a host, a path, no name and password
            const size_t slash = u.find('/', 8);
            return u.compare(0, 8, "https://") == 0 && u.size() <= 2048 && slash != std::string::npos && slash > 8 && u.find_first_of(" \t\r\n\"<>\\") == std::string::npos && u.substr(8, slash - 8).find('@') == std::string::npos;
        }
        // Reading a large file takes seconds: once for each size and time of it
        std::string sum(const std::string &kind, const std::string &path, uint64_t size) {
            std::error_code e;
            const std::string mark = std::to_string(size) + "/" + std::to_string(static_cast<long long>(fs::last_write_time(at(path), e).time_since_epoch().count())) + "/" + path;
            if(_state["mark." + kind] != mark || _state["sha." + kind].empty()) _state["sha." + kind] = hashOf(path), _state["mark." + kind] = mark, save();
            return _state["sha." + kind];
        }
        void identify() {
            const std::string of = _p.container.empty() ? there(_p.game, "data.xp3") : _p.container;
            std::error_code e;
            const std::string mark = std::to_string(sizeOf(of).value_or(0)) + "/" + std::to_string(static_cast<long long>(fs::last_write_time(at(of), e).time_since_epoch().count())) + "/" + of;
            const auto kept = unbase64(text("data"));
            if(_state["mark.data"] == mark && kept && kept->size() == 32) std::copy(kept->begin(), kept->end(), _fingerprint.begin());
            else {
                const auto archives = archivesOf(_p.container, _p.game, _p.desktop);
                _fingerprint = fingerprint(archives);
                _state["mark.data"] = archives.empty() ? "" : mark, _state["data"] = base64(_fingerprint.data(), 32), save();
            }
            _edition = editionOf(_fingerprint);
        }
        void drop() {
            for(const char *k : kFields) _state.erase(std::string("current") + k);
        }
        std::string unseal(const std::string &from, const std::string &to, const Offer &o) {
            std::ifstream f(at(from), std::ios::binary);
            uint8_t raw[kHead];
            if(!f.read(reinterpret_cast<char *>(raw), kHead)) return "storage";
            const auto h = Head::read(raw);
            if(!h || h->size != o.plain || h->sealed() != o.size) return "form";
            std::ofstream out(at(to), std::ios::binary | std::ios::trunc);
            if(!out) return "storage";
            std::vector<uint8_t> sealed(kTag + h->part), plain(h->part);
            Sha256 sum;
            for(uint64_t i = 0; i < h->parts(); ++i) {
                const size_t n = h->length(i);
                if(!f.read(reinterpret_cast<char *>(sealed.data()), static_cast<std::streamsize>(kTag + n))) return "storage";
                if(!openPart(*h, _key, i, sealed.data(), plain.data())) return "part";
                sum.add(plain.data(), n);
                if(!out.write(reinterpret_cast<const char *>(plain.data()), static_cast<std::streamsize>(n))) return "storage";
            }
            out.flush();
            if(!out) return "storage";
            return sum.hex() == o.plainSha ? "" : "plain hash";
        }
        int64_t number(const std::string &k) const {
            const auto i = _state.find(k);
            uint64_t v = 0;
            return i != _state.end() && whole(i->second, v) ? static_cast<int64_t>(v) : 0;
        }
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
                const std::string p = there(f, "patch." + kind);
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
            l.sha = sum(kind, l.path, l.size);
            if(const int64_t v = kind == "xp3" ? stamped(l.path, 0, l.size) : 0) l.version = std::to_string(v);
            l.known = _p.trusted || set("agreed").count(l.sha) != 0;
            l.active = !l.off && l.known && !l.sha.empty();
            return l;
        }
        std::string stateFile() const { return name(at(_p.own) / "state.txt"); }
        void load() {
            _state.clear();
            std::error_code e;
#if defined(KRKR_SWITCH) || defined(KRKR_TEST_NO_REPLACE)
            if(!fs::exists(at(stateFile()), e) && fs::exists(at(stateFile() + ".new"), e)) fs::rename(at(stateFile() + ".new"), at(stateFile()), e);
#endif
            std::ifstream f(at(stateFile()), std::ios::binary);
            for(std::string l; std::getline(f, l);)
                if(const size_t i = l.find('='); i != std::string::npos) _state[l.substr(0, i)] = l.substr(i + 1);
            for(const char *k : { "current", "previous" }) { // only names that this has given
                const std::string &n = _state[k];
                if(n.compare(0, 6, "patch_") != 0 || n.find_first_of("/\\:") != std::string::npos) _state[k].clear();
            }
        }
        bool save() {
            std::error_code e;
            fs::create_directories(at(_p.own), e);
            const fs::path to = at(stateFile()), part = at(stateFile() + ".new");
            {
                std::ofstream f(part, std::ios::binary | std::ios::trunc);
                // A path can hold the end of a line, and what follows would be read as a line of this file
                for(const auto &[k, v] : _state) if(!v.empty() && v.find_first_of("\r\n") == std::string::npos) f << k << '=' << v << '\n';
                f.flush();
                if(!f) return false;
            }
            replace(part, to, e);
            return !e;
        }

        Places _p;
        int64_t _packaged = 0;
        Key _fingerprint{}, _key{}; // of the game data; of the release that is offered
        std::string _edition;
        std::error_code _e;
        std::vector<Layer> _layers;
        std::map<std::string, std::string> _state;
    };

    // What a game on a desktop is started from, either way with the same result:
    //   folder   that of the game for Windows, with its archives. Only read, see DataFolder.h
    //   file     the data file of the phones. Its archives seem to lie in a folder of the app
    // root is the folder of the app. Each game gets one in it, after what is in its data.xp3: it stays the same when the game is moved, patched or gets
    // more packages, and is the same for a folder and a data file that were made of the same data.xp3.
    struct Desktop {
        std::string saves, temp; // for a console; else inside of data
        std::string error, source, open, game, data, container; // open: for engine_open_game. error: "missing", "not a game", "damaged", "folder"
        std::vector<Part> archives; // in the data file, without the patch that comes in it
        uint64_t packagedAt = 0, packagedSize = 0;

        static Desktop of(const std::string &base, const std::string &root) {
            Desktop d;
            std::error_code e;
            fs::create_directories(at(root), e);
            const fs::path all = fs::canonical(at(root), e);
            if(e) { d.error = "folder"; return d; }
            const fs::path from = fs::canonical(at(base), e);
            if(e) { d.error = "missing"; return d; }
            for(const std::string &p : { name(all), name(from) }) if(std::any_of(p.begin(), p.end(), [](unsigned char c) { return c < 0x20; })) { d.error = "folder"; return d; }
            Store::Archive first;
            if(fs::is_directory(from, e) || DataFolder::lower(from.extension().u8string()) == ".xp3") {
                const bool folder = fs::is_directory(from, e);
                d.source = "folder", d.game = name(folder ? from : from.parent_path());
                d.open = folder ? Store::find(d.game, "data.xp3") : name(from);
                const auto size = Store::sizeOf(d.open);
                std::error_code none;
                // Files that lie open go before the archive, as they always did.
                const bool loose = folder && (fs::exists(at(Store::find(d.game, "startup.tjs")), none) || fs::exists(at(Store::find(Store::find(Store::find(d.game, "data"), "system"), "initialize.tjs")), none));
                if(size) first = { "data.xp3", d.open, 0, *size };
                else if(!loose) { d.error = "not a game"; return d; }
                if(loose) d.open = d.game;
                if(DataFolder::under(d.game, name(all))) { d.error = "folder"; return d; } // else nothing could be written at all
            } else {
                first = d.take(name(from));
                if(!d.error.empty()) return d;
            }
            Sha256 h;
            if(first.path.empty()) h.add("folder\n" + d.game);
            else { const Key k = Store::fingerprint({ first }); h.add(k.data(), k.size()); }
            const fs::path mine = all / "games" / h.hex().substr(0, 16);
            d.data = name(mine);
            if(d.source == "file") {
                d.game = name(mine / "game"), d.open = name(mine / "game" / "data.xp3");
                fs::create_directories(at(d.game), e);
            }
            fs::create_directories(mine / "savedata", e);
            if(e) d.error = "folder";
            return d;
        }

        // A console has one game and one folder for it on its card: root/save, root/cache, and beside the data file the patches. No path is looked up
        // here, for not every system can do that.
        static Desktop console(const std::string &file, const std::string &root) {
            Desktop d;
            std::error_code e;
            d.data = DataFolder::tidy(root), d.saves = d.data + "/save", d.temp = d.data + "/cache/temp";
            for(const std::string &f : { d.data, d.saves, d.data + "/cache", d.temp }) {
                fs::create_directory(at(f), e);
                if(!fs::is_directory(at(f), e)) { d.error = "folder"; return d; }
            }
            if(!Store::sizeOf(file)) { d.error = "missing"; return d; }
            d.take(DataFolder::tidy(file));
            d.game = d.data + "/game", d.open = d.game + "/data.xp3"; // there is no such folder
            return d;
        }

    private:
        Store::Archive take(const std::string &file) {
            source = "file", container = file;
            const auto parts = Store::parts(file, Store::sizeOf(file).value_or(0));
            Store::Archive first;
            if(parts.empty()) { error = "damaged"; return first; }
            for(Part p : parts) {
                p.name = DataFolder::lower(p.name);
                if(p.name == "patch3.xp3") packagedAt = p.offset, packagedSize = p.size;
                else archives.push_back(p);
                if(p.name == "data.xp3") first = { p.name, file, p.offset, p.size };
            }
            if(first.path.empty()) error = "not a game";
            return first;
        }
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
            if(command == "config") return "{\"manifest\":" + Json::quoted(Config::manifest()) + "}";
            if(command == "open") { // game, folder of the app alone, cache, data file, where its patch begins, how large, version of the app, folders of the user...
                Store::Places p{ arg(0), arg(1), {}, arg(2), arg(3), num(4), num(5), static_cast<int64_t>(num(6)) };
                for(size_t i = 7; i < a.size(); ++i) if(!a[i].empty()) p.user.push_back(a[i]);
                _store.open(p), _open = true;
            } else if(command == "desktop") { // folder or file of the game, folder of the app, version of the app, 4K patch 1 or 0, more folders with patches of the user...
                _desktop = Desktop::of(arg(0), arg(1));
                if(_desktop.error.empty()) {
                    const std::string root = name(at(_desktop.data).parent_path().parent_path());
                    Store::Places p{ _desktop.game, _desktop.data + "/patches", {}, _desktop.data + "/cache", _desktop.container, _desktop.packagedAt, _desktop.packagedSize, static_cast<int64_t>(num(2)) };
                    p.desktop = true, p.layers = _desktop.data + "/layers";
                    p.user.push_back(_desktop.container.empty() ? _desktop.game : name(at(_desktop.container).parent_path()));
                    for(size_t i = 4; i < a.size(); ++i) if(!a[i].empty()) p.user.push_back(a[i]);
                    p.user.push_back(root + "/patches");
                    _store.open(p), _open = true;
                    _store.turn("emote4k", arg(3) != "0");
                }
                return "{\"error\":" + Json::quoted(_desktop.error) + ",\"source\":" + Json::quoted(_desktop.source) + ",\"open\":" + Json::quoted(_desktop.open) + ",\"game\":" + Json::quoted(_desktop.game) + ",\"data\":" +
                    Json::quoted(_desktop.data) + ",\"patches\":" + (_desktop.error.empty() ? _store.status() : "null") + "}";
            } else if(command == "console") { // data file, folder on the card, version of the app
                _desktop = Desktop::console(arg(0), arg(1));
                if(_desktop.error.empty()) {
                    Store::Places p{ _desktop.game, _desktop.data + "/state", { _desktop.data }, _desktop.data + "/cache", _desktop.container, _desktop.packagedAt, _desktop.packagedSize, static_cast<int64_t>(num(2)) };
                    p.trusted = true, p.layers = _desktop.data + "/layers";
                    _store.open(p), _open = true;
                }
                return "{\"error\":" + Json::quoted(_desktop.error) + ",\"source\":" + Json::quoted(_desktop.source) + ",\"open\":" + Json::quoted(_desktop.open) + ",\"game\":" + Json::quoted(_desktop.game) + ",\"data\":" +
                    Json::quoted(_desktop.data) + ",\"patches\":" + (_desktop.error.empty() ? _store.status() : "null") + "}";
            } else if(!_open) return "{\"error\":\"not open\"}";
            else if(command == "scan") _store.scan();
            else if(command == "on" || command == "off") _store.turn(arg(0), command == "on");
            else if(command == "agree") _store.agree(arg(0));
            else if(command == "skip") _store.skip(arg(0));
            else if(command == "starting") _store.starting();
            else if(command == "running") _store.running();
            else if(command == "restore") _store.restore();
            else if(command == "offer") {
                _offer = _store.offer(given);
                return "{\"status\":" + Json::quoted(_offer.status) + ",\"version\":" + Json::quoted(_offer.version) + ",\"sha256\":" + Json::quoted(_offer.sha) + ",\"size\":" + std::to_string(_offer.size) + ",\"url\":" + Json::quoted(_offer.url) + ",\"changelog\":" + Json::quoted(_offer.changelog) + "}";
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
        Desktop desktop() { const std::lock_guard<std::mutex> lock(_mutex); return _desktop; } // game is empty when "desktop" was not asked for

    private:
        std::mutex _mutex;
        Store _store;
        Offer _offer;
        Desktop _desktop;
        bool _open = false;
    };
} // namespace patches
