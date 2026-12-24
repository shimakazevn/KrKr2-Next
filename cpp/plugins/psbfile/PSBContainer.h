//
// PSBContainer.h — from the bytes of a file to a model: wrapper, then structure, then resources. Nothing of the engine is needed.
//
// emoteplayer.dll itself opens plain PSB files only; what lies around them (LZ4 frames, MDF) was taken off by whoever handed them over.
// One buffer goes all the way: each step gives it back in the exact size, and the picture of a model, which is nearly all of it, is
// not copied again.
//
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include <lz4.h>
#include <lz4frame.h>
#include <zlib.h>

#include "../motionplayer/core/PsbObject.h"

namespace PSB::Container {

    using Bytes = std::vector<std::uint8_t>;

    enum class Error { None, TooShort, BadFrame, CutFrame, FrameTooBig, BadMdf, MdfTooBig, NotPsb, NoResource };
    inline const char *text(Error e) {
        static const char *const words[] = { "ok", "too short", "damaged LZ4 frame", "LZ4 frame is cut off", "LZ4 frame claims an impossible size",
                                             "damaged MDF", "MDF claims an impossible size", "not a PSB file",
                                             "resource is not in the file" };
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

    // A plain PSB image of which any part can be had, again and again: only what is asked for comes into memory.
    class Source {
    public:
        virtual ~Source() = default;
        virtual size_t size() const = 0;
        virtual bool read(size_t at, size_t size, std::uint8_t *out) const = 0; // false: there is no such part, or it is damaged
    };

    // An LZ4 frame that is unpacked only where somebody reads: its blocks do not need each other, and all but the last have the same
    // size. The checksum over everything is not looked at then; a damaged block is noticed when it is read.
    class Frame : public Source {
    public:
        // Takes the bytes over if they are such a frame, or leaves them alone.
        static std::shared_ptr<const Frame> open(Bytes &b) {
            if(!isLz4(b) || b.size() < 19) return nullptr;
            LZ4F_dctx *raw = nullptr;
            if(LZ4F_isError(LZ4F_createDecompressionContext(&raw, LZ4F_VERSION))) return nullptr;
            const std::unique_ptr<LZ4F_dctx, void (*)(LZ4F_dctx *)> context(raw, [](LZ4F_dctx *c) { LZ4F_freeDecompressionContext(c); });
            LZ4F_frameInfo_t info{};
            size_t at = b.size();
            if(LZ4F_isError(LZ4F_getFrameInfo(raw, &info, b.data(), &at)) || info.blockMode != LZ4F_blockIndependent || !info.contentSize || info.dictID ||
               info.contentSize > static_cast<std::uint64_t>(b.size()) * 255 + 64)
                return nullptr;
            auto f = std::make_shared<Frame>();
            f->_size = static_cast<size_t>(info.contentSize);
            f->_block = size_t{ 1 } << (8 + 2 * static_cast<int>(info.blockSizeID)); // 4: 64 KB to 7: 4 MB
            for(;;) {
                if(b.size() - at < 4) return nullptr;
                const std::uint32_t size = word(b, at), bytes = size & 0x7FFFFFFFu;
                at += 4;
                if(size == 0) break;
                if(bytes > b.size() - at) return nullptr;
                f->_blocks.push_back({ at, bytes, size >> 31 != 0 });
                at += bytes + (info.blockChecksumFlag ? 4 : 0);
                if(at > b.size()) return nullptr;
            }
            if(f->_blocks.size() != (f->_size + f->_block - 1) / f->_block) return nullptr;
            f->_bytes = std::move(b);
            b = Bytes();
            return f;
        }
        size_t size() const override { return _size; }
        bool read(size_t at, size_t size, std::uint8_t *out) const override {
            if(at > _size || size > _size - at) return false;
            Bytes whole;
            while(size) {
                const size_t n = at / _block, skip = at % _block, length = std::min(_block, _size - n * _block), take = std::min(size, length - skip);
                const Block &k = _blocks[n];
                const auto *from = reinterpret_cast<const char *>(_bytes.data() + k.at);
                if(k.plain) {
                    if(k.size != length) return false;
                    std::memcpy(out, from + skip, take);
                } else if(skip == 0) {
                    const int got = LZ4_decompress_safe_partial(from, reinterpret_cast<char *>(out), static_cast<int>(k.size), static_cast<int>(take), static_cast<int>(take));
                    if(got < 0 || static_cast<size_t>(got) != take) return false;
                } else {
                    whole.resize(length);
                    if(LZ4_decompress_safe(from, reinterpret_cast<char *>(whole.data()), static_cast<int>(k.size), static_cast<int>(length)) != static_cast<int>(length)) return false;
                    std::memcpy(out, whole.data() + skip, take);
                }
                at += take, out += take, size -= take;
            }
            return true;
        }

    private:
        struct Block {
            size_t at;
            std::uint32_t size;
            bool plain;
        };
        Bytes _bytes;
        std::vector<Block> _blocks;
        size_t _size = 0, _block = 0;
    };

    struct Model {
        std::shared_ptr<const motion::core::PsbObject> structure;
        std::vector<Bytes> main, extra;
        // Of a model whose resources are read when they are wanted: where each lies. They are not in "main" and "extra" then.
        std::shared_ptr<const Source> source;
        std::vector<std::pair<size_t, size_t>> mainAt, extraAt;
    };
    inline Error fetch(const Source &f, std::pair<size_t, size_t> place, Bytes &out) {
        if(place.first > f.size() || place.second > f.size() - place.first) return Error::NoResource;
        out.resize(place.second);
        return f.read(place.first, place.second, out.data()) ? Error::None : Error::BadFrame;
    }
    // As split(), but it reads only what the structure needs.
    inline bool splitLazily(const std::shared_ptr<const Source> &f, std::uint32_t seed, Model &m) {
        using motion::core::PsbObject;
        std::uint8_t head[0x38] = {};
        if(f->size() < sizeof head || !f->read(0, sizeof head, head) || std::memcmp(head, "PSB", 4) != 0) return false;
        for(const std::uint32_t key : { seed ? seed : motion::core::PsbCipher::kSeed, motion::core::PsbCipher::kSeed }) {
            const size_t part = PsbObject::structureSize(head, sizeof head, f->size(), key);
            if(part < 0x28) continue;
            Bytes b(part);
            if(!f->read(0, part, b.data())) return false;
            try {
                m.structure = std::make_shared<const PsbObject>(std::move(b), key);
            } catch(const std::exception &) {
                continue;
            }
            m.source = f;
            for(const bool extra : { false, true }) {
                const std::uint32_t count = m.structure->resourceCount(extra);
                (extra ? m.extra : m.main).resize(count);
                auto &places = extra ? m.extraAt : m.mainAt;
                for(std::uint32_t i = 0; i < count; ++i) places.push_back(m.structure->resourceAt(i, extra));
            }
            return true;
        }
        return false;
    }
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
