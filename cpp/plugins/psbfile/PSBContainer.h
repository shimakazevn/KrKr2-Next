//
// PSBContainer.h — from the bytes of a file to a model: wrapper, then structure, then resources. Nothing of the engine is needed.
//
// emoteplayer.dll itself opens plain PSB files only; what lies around them (LZ4 frames, MDF) was taken off by whoever handed them over.
// One buffer goes all the way: each step gives it back in the exact size, and the picture of a model, which is nearly all of it, is
// not copied again.
//
#pragma once

#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include <lz4frame.h>
#include <zlib.h>

#include "../motionplayer/core/PsbObject.h"

namespace PSB::Container {

    using Bytes = std::vector<std::uint8_t>;

    enum class Error { None, TooShort, BadFrame, CutFrame, FrameTooBig, BadMdf, MdfTooBig, NotPsb };
    inline const char *text(Error e) {
        static const char *const words[] = { "ok", "too short", "damaged LZ4 frame", "LZ4 frame is cut off", "LZ4 frame claims an impossible size",
                                             "damaged MDF", "MDF claims an impossible size", "not a PSB file" };
        return words[static_cast<int>(e)];
    }

    inline std::uint32_t word(const Bytes &b, size_t at) {
        std::uint32_t v;
        std::memcpy(&v, b.data() + at, 4);
        return v;
    }
    inline bool isLz4(const Bytes &b) { return b.size() >= 7 && word(b, 0) == 0x184D2204u; }
    inline bool isMdf(const Bytes &b) { return b.size() >= 8 && (word(b, 0) & ~0x202020u) == 0x0046444Du; }

    inline Error unpackLz4(Bytes &b) {
        LZ4F_dctx *raw = nullptr;
        if(LZ4F_isError(LZ4F_createDecompressionContext(&raw, LZ4F_VERSION))) return Error::BadFrame;
        const std::unique_ptr<LZ4F_dctx, void (*)(LZ4F_dctx *)> context(raw, [](LZ4F_dctx *c) { LZ4F_freeDecompressionContext(c); });
        LZ4F_frameInfo_t info{};
        size_t in = b.size();
        if(LZ4F_isError(LZ4F_getFrameInfo(raw, &info, b.data(), &in))) return Error::BadFrame;
        // A byte of LZ4 gives at most 255. What a frame says of itself is not believed beyond that.
        const std::uint64_t most = static_cast<std::uint64_t>(b.size()) * 255 + 64;
        if(info.contentSize > most) return Error::FrameTooBig;
        Bytes out(info.contentSize ? static_cast<size_t>(info.contentSize) : b.size() * 4 + 64);
        size_t have = 0, more = 1;
        while(more != 0) {
            if(have == out.size()) {
                if(info.contentSize) { // only the end mark and the checksum are left
                    size_t none = 0, rest = b.size() - in;
                    std::uint8_t spare = 0;
                    if(rest == 0) return Error::CutFrame;
                    more = LZ4F_decompress(raw, &spare, &none, b.data() + in, &rest, nullptr);
                    if(LZ4F_isError(more)) return Error::BadFrame;
                    if(rest == 0 && more != 0) return Error::BadFrame;
                    in += rest;
                    continue;
                }
                out.resize(out.size() * 2);
            }
            size_t to = out.size() - have, from = b.size() - in;
            if(from == 0) return Error::CutFrame;
            more = LZ4F_decompress(raw, out.data() + have, &to, b.data() + in, &from, nullptr);
            if(LZ4F_isError(more)) return Error::BadFrame;
            if(to == 0 && from == 0 && more != 0) return Error::BadFrame;
            in += from;
            have += to;
        }
        out.resize(have);
        b = std::move(out);
        return Error::None;
    }

    inline Error unpackMdf(Bytes &b) {
        const std::uint32_t size = word(b, 4);
        if(size > static_cast<std::uint64_t>(b.size()) * 1032 + 64) return Error::MdfTooBig; // the most that deflate can do
        Bytes out(size);
        uLongf have = size;
        if(uncompress(out.data(), &have, b.data() + 8, static_cast<uLong>(b.size() - 8)) != Z_OK || have != size) return Error::BadMdf;
        b = std::move(out);
        return Error::None;
    }

    // Takes the wrappers off, one inside of the other if need be.
    inline Error unwrap(Bytes &b) {
        for(int depth = 0; depth < 4; ++depth) {
            Error e = Error::None;
            if(isLz4(b)) e = unpackLz4(b);
            else if(isMdf(b)) e = unpackMdf(b);
            else return b.size() < 0x28 ? Error::TooShort : Error::None;
            if(e != Error::None) return e;
        }
        return Error::NotPsb;
    }

    struct Model {
        std::shared_ptr<const motion::core::PsbObject> structure;
        std::vector<Bytes> main, extra;
    };
    // Takes a plain file apart. False, and the bytes stay as they are, if it is none that can be read.
    inline bool split(Bytes &b, std::uint32_t seed, Model &m) {
        m.structure = motion::core::PsbObject::structure(b.data(), b.size(), seed);
        if(!m.structure) return false;
        // The largest picture takes the buffer over at the end; everything else is copied out of it before.
        size_t bigAt = 0, bigSize = 0;
        std::uint32_t big = 0;
        const auto place = [&](std::uint32_t i, bool extra) {
            const auto [at, size] = m.structure->resourceAt(i, extra);
            const bool there = at <= b.size() && size <= b.size() - at; // damaged: it stays empty
            return std::pair<size_t, size_t>(there ? at : 0, there ? size : 0);
        };
        m.main.resize(m.structure->resourceCount(false));
        m.extra.resize(m.structure->resourceCount(true));
        for(std::uint32_t i = 0; i < m.main.size(); ++i)
            if(const auto [at, size] = place(i, false); size > bigSize) bigAt = at, bigSize = size, big = i;
        for(const bool extra : { false, true }) {
            auto &all = extra ? m.extra : m.main;
            for(std::uint32_t i = 0; i < all.size(); ++i) {
                if(!extra && bigSize && i == big) continue;
                const auto [at, size] = place(i, extra);
                all[i].assign(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + size));
            }
        }
        if(bigSize) {
            b.resize(bigAt + bigSize);
            b.erase(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(bigAt));
            m.main[big] = std::move(b);
        }
        b = Bytes();
        return true;
    }

} // namespace PSB::Container
