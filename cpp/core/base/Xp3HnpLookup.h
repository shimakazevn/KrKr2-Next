// Lightweight xp3hnp (SipHash-2-4 + BLAKE2s-256) filename hash lookup
// Matches Cxdec_Tools/src/crypto/cx_hash.rs bit-for-bit with zero extra deps.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>
#include "tjsString.h"

namespace xp3hnp {

inline bool IsHexCharLower(tjs_char c) {
    return (c >= TJS_W('0') && c <= TJS_W('9')) ||
           (c >= TJS_W('a') && c <= TJS_W('f'));
}

inline bool IsHexLen(const tjs_char *s, size_t len, size_t want) {
    if(len != want) return false;
    for(size_t i = 0; i < len; ++i) {
        if(!IsHexCharLower(s[i])) return false;
    }
    return true;
}

inline bool IsHashedEntryPath(const ttstr &name) {
    const tjs_char *p = name.c_str();
    const size_t len = static_cast<size_t>(name.GetLen());
    size_t start = 0;
    for(size_t i = 0; i <= len; ++i) {
        if(i == len || p[i] == TJS_W('/')) {
            const size_t seg_len = i - start;
            if(i == len) {
                if(IsHexLen(p + start, seg_len, 64)) return true;
            } else {
                if(IsHexLen(p + start, seg_len, 16)) return true;
            }
            start = i + 1;
        }
    }
    return false;
}

inline void AppendUtf16LeLower(std::vector<uint8_t> &out, const tjs_char *s, size_t len) {
    out.reserve(out.size() + len * 2);
    for(size_t i = 0; i < len; ++i) {
        uint16_t ch = static_cast<uint16_t>(s[i]);
        if(ch >= 'A' && ch <= 'Z') ch = static_cast<uint16_t>(ch + ('a' - 'A'));
        out.push_back(static_cast<uint8_t>(ch & 0xFF));
        out.push_back(static_cast<uint8_t>((ch >> 8) & 0xFF));
    }
}

inline std::vector<uint8_t> MakeInput(const ttstr &value, const char *domain = "xp3hnp") {
    std::vector<uint8_t> out;
    AppendUtf16LeLower(out, value.c_str(), static_cast<size_t>(value.GetLen()));
    if(domain && *domain) {
        const size_t dlen = std::strlen(domain);
        out.reserve(out.size() + dlen * 2);
        for(size_t i = 0; i < dlen; ++i) {
            out.push_back(static_cast<uint8_t>(domain[i]));
            out.push_back(0);
        }
    }
    return out;
}

inline uint64_t LoadU64Le(const uint8_t *p) {
    return static_cast<uint64_t>(p[0]) |
           (static_cast<uint64_t>(p[1]) << 8) |
           (static_cast<uint64_t>(p[2]) << 16) |
           (static_cast<uint64_t>(p[3]) << 24) |
           (static_cast<uint64_t>(p[4]) << 32) |
           (static_cast<uint64_t>(p[5]) << 40) |
           (static_cast<uint64_t>(p[6]) << 48) |
           (static_cast<uint64_t>(p[7]) << 56);
}

inline uint32_t LoadU32Le(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline uint64_t RotL64(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
inline uint32_t RotR32(uint32_t x, int r) { return (x >> r) | (x << (32 - r)); }

inline void SipRound(uint64_t &v0, uint64_t &v1, uint64_t &v2, uint64_t &v3) {
    v0 += v1; v1 = RotL64(v1, 13); v1 ^= v0; v0 = RotL64(v0, 32);
    v2 += v3; v3 = RotL64(v3, 16); v3 ^= v2;
    v0 += v3; v3 = RotL64(v3, 21); v3 ^= v0;
    v2 += v1; v1 = RotL64(v1, 17); v1 ^= v2; v2 = RotL64(v2, 32);
}

inline ttstr BytesToHexLower(const uint8_t *data, size_t len) {
    static const tjs_char kHex[] = TJS_W("0123456789abcdef");
    ttstr out;
    tjs_char *buf = out.AllocBuffer(static_cast<tjs_uint>(len * 2));
    for(size_t i = 0; i < len; ++i) {
        buf[i * 2] = kHex[(data[i] >> 4) & 0xF];
        buf[i * 2 + 1] = kHex[data[i] & 0xF];
    }
    buf[len * 2] = 0;
    out.FixLen();
    return out;
}

inline ttstr PathHashHexLower(const ttstr &dir, const char *domain = "xp3hnp") {
    const std::vector<uint8_t> data = MakeInput(dir, domain);
    uint64_t v0 = 0x736f6d6570736575ULL;
    uint64_t v1 = 0x646f72616e646f6dULL;
    uint64_t v2 = 0x6c7967656e657261ULL;
    uint64_t v3 = 0x7465646279746573ULL;

    size_t i = 0;
    while(i + 8 <= data.size()) {
        const uint64_t m = LoadU64Le(data.data() + i);
        v3 ^= m;
        SipRound(v0, v1, v2, v3);
        SipRound(v0, v1, v2, v3);
        v0 ^= m;
        i += 8;
    }

    uint64_t tail = static_cast<uint64_t>(data.size() & 0xFF) << 56;
    for(size_t j = 0; i + j < data.size(); ++j) {
        tail |= static_cast<uint64_t>(data[i + j]) << (8 * j);
    }
    v3 ^= tail;
    SipRound(v0, v1, v2, v3);
    SipRound(v0, v1, v2, v3);
    v0 ^= tail;

    v2 ^= 0xFFULL;
    for(int r = 0; r < 4; ++r) SipRound(v0, v1, v2, v3);

    const uint64_t h = v0 ^ v1 ^ v2 ^ v3;
    uint8_t out[8];
    for(int j = 0; j < 8; ++j) out[j] = static_cast<uint8_t>((h >> (8 * j)) & 0xFF);
    return BytesToHexLower(out, 8);
}

inline void Blake2sG(uint32_t v[16], int a, int b, int c, int d, uint32_t x, uint32_t y) {
    v[a] += v[b] + x; v[d] = RotR32(v[d] ^ v[a], 16);
    v[c] += v[d];     v[b] = RotR32(v[b] ^ v[c], 12);
    v[a] += v[b] + y; v[d] = RotR32(v[d] ^ v[a], 8);
    v[c] += v[d];     v[b] = RotR32(v[b] ^ v[c], 7);
}

inline void Blake2sCompress(uint32_t h[8], const uint8_t block[64], uint64_t counter, bool last) {
    static const uint32_t kIV[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };
    static const uint8_t kSigma[10][16] = {
        {  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15 },
        { 14, 10,  4,  8,  9, 15, 13,  6,  1, 12,  0,  2, 11,  7,  5,  3 },
        { 11,  8, 12,  0,  5,  2, 15, 13, 10, 14,  3,  6,  7,  1,  9,  4 },
        {  7,  9,  3,  1, 13, 12, 11, 14,  2,  6,  5, 10,  4,  0, 15,  8 },
        {  9,  0,  5,  7,  2,  4, 10, 15, 14,  1, 11, 12,  6,  8,  3, 13 },
        {  2, 12,  6, 10,  0, 11,  8,  3,  4, 13,  7,  5, 15, 14,  1,  9 },
        { 12,  5,  1, 15, 14, 13,  4, 10,  0,  7,  6,  3,  9,  2,  8, 11 },
        { 13, 11,  7, 14, 12,  1,  3,  9,  5,  0, 15,  4,  8,  6,  2, 10 },
        {  6, 15, 14,  9, 11,  3,  0,  8, 12,  2, 13,  7,  1,  4, 10,  5 },
        { 10,  2,  8,  4,  7,  6,  1,  5, 15, 11,  9, 14,  3, 12, 13,  0 },
    };
    uint32_t m[16];
    for(int i = 0; i < 16; ++i) m[i] = LoadU32Le(block + i * 4);
    uint32_t v[16];
    for(int i = 0; i < 8; ++i) v[i] = h[i];
    for(int i = 0; i < 8; ++i) v[i + 8] = kIV[i];
    v[12] ^= static_cast<uint32_t>(counter & 0xFFFFFFFFULL);
    v[13] ^= static_cast<uint32_t>((counter >> 32) & 0xFFFFFFFFULL);
    if(last) v[14] = ~v[14];
    for(int r = 0; r < 10; ++r) {
        const uint8_t *s = kSigma[r];
        Blake2sG(v, 0, 4,  8, 12, m[s[ 0]], m[s[ 1]]);
        Blake2sG(v, 1, 5,  9, 13, m[s[ 2]], m[s[ 3]]);
        Blake2sG(v, 2, 6, 10, 14, m[s[ 4]], m[s[ 5]]);
        Blake2sG(v, 3, 7, 11, 15, m[s[ 6]], m[s[ 7]]);
        Blake2sG(v, 0, 5, 10, 15, m[s[ 8]], m[s[ 9]]);
        Blake2sG(v, 1, 6, 11, 12, m[s[10]], m[s[11]]);
        Blake2sG(v, 2, 7,  8, 13, m[s[12]], m[s[13]]);
        Blake2sG(v, 3, 4,  9, 14, m[s[14]], m[s[15]]);
    }
    for(int i = 0; i < 8; ++i) h[i] ^= v[i] ^ v[i + 8];
}

inline ttstr FileHashHexLower(const ttstr &leaf, const char *domain = "xp3hnp") {
    const std::vector<uint8_t> data = MakeInput(leaf, domain);
    uint32_t h[8] = {
        0x6a09e667u ^ 0x01010020u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu,               0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };
    size_t off = 0;
    while(data.size() - off > 64) {
        Blake2sCompress(h, data.data() + off, off + 64, false);
        off += 64;
    }
    uint8_t block[64] = {};
    if(data.size() > off) std::memcpy(block, data.data() + off, data.size() - off);
    Blake2sCompress(h, block, data.size(), true);

    uint8_t out[32];
    for(int i = 0; i < 8; ++i) {
        out[i * 4 + 0] = static_cast<uint8_t>(h[i] & 0xFF);
        out[i * 4 + 1] = static_cast<uint8_t>((h[i] >> 8) & 0xFF);
        out[i * 4 + 2] = static_cast<uint8_t>((h[i] >> 16) & 0xFF);
        out[i * 4 + 3] = static_cast<uint8_t>((h[i] >> 24) & 0xFF);
    }
    return BytesToHexLower(out, 32);
}

inline void SplitDirAndFile(const ttstr &path, ttstr &dir, ttstr &leaf) {
    const tjs_char *p = path.c_str();
    const tjs_int len = path.GetLen();
    tjs_int last = -1;
    for(tjs_int i = 0; i < len; ++i) {
        if(p[i] == TJS_W('/')) last = i;
    }
    if(last >= 0) {
        dir = ttstr(p, last + 1);
        leaf = ttstr(p + last + 1, len - last - 1);
    } else {
        dir.Clear();
        leaf = path;
    }
}

} // namespace xp3hnp
