// What a published patch is sealed with, and how it is opened. Used by the app, by the tool that makes releases and by the tests alike.
//
// The manifest is one flat object of JSON, signed as it is with Ed25519: {"manifest": base64, "signature": base64, "signer": name of the key}.
// The patch is sealed in parts with XChaCha20-Poly1305, so that it can be opened piece by piece and nothing of a part shows before all of it is
// right. The key of a release is a random one. It stands in the manifest once for each edition of the game data it is for, wrapped with a key that
// is made (HKDF-SHA256) of the fingerprint of that data and a secret of the app: without the game nobody gets it from the manifest alone.
//
// File: "MTSUENC1", u32 1, u32 size of a part, u64 size of the patch, 16 bytes for the nonces; then for each part its tag (16) and its bytes.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include "monocypher.h"
#include "monocypher-ed25519.h"

namespace patches {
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
        std::array<uint8_t, 32> bytes() {
            hex();
            std::array<uint8_t, 32> b;
            for(size_t i = 0; i < 32; ++i) b[i] = static_cast<uint8_t>(_h[i / 4] >> (24 - 8 * (i % 4)));
            return b;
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
            if(text.size() > 262144 || !j.object(&out, 0)) return std::nullopt;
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

    using Key = std::array<uint8_t, 32>;
    using Bytes = std::vector<uint8_t>;

    inline std::string base64(const uint8_t *p, size_t n) {
        static const char *const s = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        for(size_t i = 0; i < n; i += 3) {
            const uint32_t v = uint32_t(p[i]) << 16 | (i + 1 < n ? uint32_t(p[i + 1]) << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
            out += s[v >> 18], out += s[v >> 12 & 63], out += i + 1 < n ? s[v >> 6 & 63] : '=', out += i + 2 < n ? s[v & 63] : '=';
        }
        return out;
    }
    inline std::optional<Bytes> unbase64(const std::string &s) {
        if(s.empty() || s.size() % 4) return std::nullopt;
        Bytes out;
        for(size_t i = 0; i < s.size(); i += 4) {
            uint32_t v = 0;
            int pad = 0;
            for(size_t j = 0; j < 4; ++j) {
                const char c = s[i + j];
                const int d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
                if(d < 0 ? c != '=' || i + 4 != s.size() || j < 2 : pad > 0) return std::nullopt;
                pad += d < 0, v = v << 6 | static_cast<uint32_t>(d < 0 ? 0 : d);
            }
            out.push_back(static_cast<uint8_t>(v >> 16));
            if(pad < 2) out.push_back(static_cast<uint8_t>(v >> 8));
            if(pad < 1) out.push_back(static_cast<uint8_t>(v));
        }
        return out;
    }

    inline Key sha256(const Bytes &b) {
        Sha256 h;
        h.add(b.data(), b.size());
        return h.bytes();
    }
    inline Key hmac(const uint8_t *key, size_t n, const Bytes &text) { // n is at most 64 here
        uint8_t in[64] = {}, out[64] = {};
        for(size_t i = 0; i < 64; ++i) in[i] = static_cast<uint8_t>((i < n ? key[i] : 0) ^ 0x36), out[i] = static_cast<uint8_t>((i < n ? key[i] : 0) ^ 0x5c);
        Sha256 a, b;
        a.add(in, 64), a.add(text.data(), text.size());
        const Key inner = a.bytes();
        b.add(out, 64), b.add(inner.data(), inner.size());
        return b.bytes();
    }
    // RFC 5869, one block
    inline Key hkdf(const Key &secret, const Key &salt, const std::string &info) {
        const Key prk = hmac(salt.data(), salt.size(), Bytes(secret.begin(), secret.end()));
        Bytes last(info.begin(), info.end());
        last.push_back(1);
        return hmac(prk.data(), prk.size(), last);
    }

    // What the manifest may say of an edition of the game data; its fingerprint itself is never published.
    inline std::string editionOf(const Key &fingerprint) {
        Bytes b(fingerprint.begin(), fingerprint.end());
        const char *const what = "maitetsu edition";
        b.insert(b.end(), what, what + std::strlen(what));
        Sha256 h;
        h.add(b.data(), b.size());
        return h.hex().substr(0, 16);
    }
    inline Key wrappingKey(const Key &secret, const Key &fingerprint, const std::string &keyId) { return hkdf(secret, fingerprint, "maitetsu patch key 1|" + keyId); }

    // nonce (24), tag (16), key (32), in base64; it belongs to one version of one edition
    inline std::string wrap(const Key &data, const Key &with, const std::string &bound, const uint8_t (&nonce)[24]) {
        uint8_t b[72];
        std::memcpy(b, nonce, 24);
        crypto_aead_lock(b + 40, b + 24, with.data(), nonce, reinterpret_cast<const uint8_t *>(bound.data()), bound.size(), data.data(), 32);
        return base64(b, 72);
    }
    inline std::optional<Key> unwrap(const std::string &text, const Key &with, const std::string &bound) {
        const auto b = unbase64(text);
        Key k;
        if(!b || b->size() != 72 || crypto_aead_unlock(k.data(), b->data() + 24, with.data(), b->data(), reinterpret_cast<const uint8_t *>(bound.data()), bound.size(), b->data() + 40, 32)) return std::nullopt;
        return k;
    }

    constexpr size_t kHead = 40, kTag = 16, kPart = 1 << 20, kLargestPart = 1 << 22;
    struct Head {
        uint8_t raw[kHead] = {};
        uint32_t part = 0;
        uint64_t size = 0;
        static Head make(uint32_t part, uint64_t size, const uint8_t (&nonce)[16]) {
            Head h;
            h.part = part, h.size = size;
            std::memcpy(h.raw, "MTSUENC1", 8), h.raw[8] = 1;
            for(int i = 0; i < 4; ++i) h.raw[12 + i] = static_cast<uint8_t>(part >> 8 * i);
            for(int i = 0; i < 8; ++i) h.raw[16 + i] = static_cast<uint8_t>(size >> 8 * i);
            std::memcpy(h.raw + 24, nonce, 16);
            return h;
        }
        static std::optional<Head> read(const uint8_t *b) {
            Head h;
            std::memcpy(h.raw, b, kHead);
            if(std::memcmp(b, "MTSUENC1", 8) != 0 || b[8] != 1 || b[9] || b[10] || b[11]) return std::nullopt;
            for(int i = 3; i >= 0; --i) h.part = h.part << 8 | b[12 + i];
            for(int i = 7; i >= 0; --i) h.size = h.size << 8 | b[16 + i];
            if(h.part < 1024 || h.part > kLargestPart || h.size == 0 || h.size >> 40) return std::nullopt;
            return h;
        }
        uint64_t parts() const { return (size + part - 1) / part; }
        uint64_t sealed() const { return kHead + parts() * kTag + size; }
        size_t length(uint64_t i) const { return static_cast<size_t>(std::min<uint64_t>(part, size - i * part)); }
        // number of the part and whether it is the last: none can be left out, doubled or moved
        void nonce(uint64_t i, uint8_t (&n)[24]) const {
            std::memcpy(n, raw + 24, 16);
            for(int k = 0; k < 8; ++k) n[16 + k] = static_cast<uint8_t>(i >> 8 * k);
        }
        std::array<uint8_t, kHead + 9> bound(uint64_t i) const {
            std::array<uint8_t, kHead + 9> a;
            std::memcpy(a.data(), raw, kHead);
            for(int k = 0; k < 8; ++k) a[kHead + static_cast<size_t>(k)] = static_cast<uint8_t>(i >> 8 * k);
            a[kHead + 8] = i + 1 == parts();
            return a;
        }
    };
    // to: tag and bytes of the part
    inline void sealPart(const Head &h, const Key &key, uint64_t i, const uint8_t *from, uint8_t *to) {
        uint8_t n[24];
        h.nonce(i, n);
        const auto a = h.bound(i);
        crypto_aead_lock(to + kTag, to, key.data(), n, a.data(), a.size(), from, h.length(i));
    }
    inline bool openPart(const Head &h, const Key &key, uint64_t i, const uint8_t *from, uint8_t *to) {
        uint8_t n[24];
        h.nonce(i, n);
        const auto a = h.bound(i);
        return crypto_aead_unlock(to, from, key.data(), n, a.data(), a.size(), from + kTag, h.length(i)) == 0;
    }

    // The manifest inside, when one of these keys has signed it
    inline std::optional<std::string> signedText(const std::string &envelope, const std::map<std::string, Key> &signers) {
        const auto j = Json::read(envelope);
        if(!j) return std::nullopt;
        const auto get = [&](const char *k) { const auto i = j->find(k); return i == j->end() ? std::string() : i->second; };
        const auto text = unbase64(get("manifest")), sign = unbase64(get("signature"));
        const auto key = signers.find(get("signer"));
        if(!text || !sign || sign->size() != 64 || key == signers.end() || crypto_ed25519_check(sign->data(), key->second.data(), text->data(), text->size())) return std::nullopt;
        return std::string(text->begin(), text->end());
    }
} // namespace patches
