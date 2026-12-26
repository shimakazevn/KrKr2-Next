//
// "KPSW" container written by mobile/asset_pack/psb_webp.py.
//
// It holds one PSB file whose RGBA8 textures are WebP or AVIF images and whose other
// bytes are deflated. Unpacking gives back the PSB image that the normal
// loader expects (byte for byte when the textures were packed losslessly), so
// nothing after the unpacking has to know about the container.
//
// All integers are little endian:
//   char[4] "KPSW"; u32 version (1); u32 rawSize; u32 stripCount;
//   u32 restSize; u32 restPackedSize;
//   strips[stripCount] { u32 offset, width, height, imageSize }  // by offset
//   restPackedSize bytes : zlib stream of every byte outside the strips
//   the images, in strip order
//
// A big texture is cut into horizontal strips, which are decoded in parallel.
//
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <system_error>
#include <thread>
#include <vector>

#include <webp/decode.h>
#include <zlib.h>

#include "../../core/visual/AvifDecode.h"
#include "PSBContainer.h"

namespace PSB::PSBPacked {

    inline constexpr size_t kHeaderSize = 24;
    inline constexpr size_t kStripSize = 16;
    inline constexpr std::uint32_t kMaxSide = 16383; // limit of WebP

    inline std::uint32_t readU32(const std::uint8_t *p) {
        return static_cast<std::uint32_t>(p[0]) |
            static_cast<std::uint32_t>(p[1]) << 8 |
            static_cast<std::uint32_t>(p[2]) << 16 |
            static_cast<std::uint32_t>(p[3]) << 24;
    }

    // One WebP or AVIF image, which must be exactly w x h, as RGBA8.
    inline bool decodeImage(const std::uint8_t *data, size_t size, int w, int h,
                            std::uint8_t *out) {
        if(TVPAvif::isAvif(data, size)) {
            const auto d = TVPAvif::open(data, size, 1);
            return d && d->image->width == static_cast<std::uint32_t>(w) &&
                d->image->height == static_cast<std::uint32_t>(h) &&
                TVPAvif::toRGBA(d.get(), out,
                                static_cast<std::uint32_t>(w) * 4);
        }
        int gotW = 0, gotH = 0;
        return WebPGetInfo(data, size, &gotW, &gotH) && gotW == w &&
            gotH == h &&
            WebPDecodeRGBAInto(data, size, out,
                               static_cast<size_t>(w) * h * 4, w * 4);
    }

    inline bool isPacked(const std::uint8_t *data, size_t size) {
        return size >= kHeaderSize && std::memcmp(data, "KPSW", 4) == 0;
    }

    // The PSB image in it, of which any part can be had: a texture is decoded when it is asked for, the other bytes are kept.
    class Packed : public Container::Source {
    public:
        // Takes the bytes over, or leaves them alone if they are damaged.
        static std::shared_ptr<const Packed> open(std::vector<std::uint8_t> &file) {
            const std::uint8_t *data = file.data();
            const size_t size = file.size();
            if(!isPacked(data, size) || readU32(data + 4) != 1)
                return nullptr;
            auto p = std::make_shared<Packed>();
            p->_size = readU32(data + 8);
            const size_t count = readU32(data + 12);
            const size_t restSize = readU32(data + 16);
            const size_t restPacked = readU32(data + 20);
            if(count > (size - kHeaderSize) / kStripSize || restSize > p->_size || p->_size > 0x7FFFFFFF)
                return nullptr;
            size_t pos = kHeaderSize + count * kStripSize;
            if(restPacked > size - pos)
                return nullptr;
            const size_t rest = pos;
            pos += restPacked;

            p->_strips.resize(count);
            size_t end = 0, stripBytes = 0;
            for(size_t i = 0; i < count; ++i) {
                const std::uint8_t *e = data + kHeaderSize + i * kStripSize;
                const std::uint32_t w = readU32(e + 4), h = readU32(e + 8);
                Strip &s = p->_strips[i];
                s.offset = readU32(e);
                s.imageSize = readU32(e + 12);
                if(w == 0 || h == 0 || w > kMaxSide || h > kMaxSide)
                    return nullptr;
                s.width = static_cast<int>(w);
                s.height = static_cast<int>(h);
                s.bytes = static_cast<size_t>(w) * h * 4;
                if(s.offset < end || s.offset > p->_size ||
                   s.bytes > p->_size - s.offset || s.imageSize > size - pos)
                    return nullptr;
                s.image = pos;
                pos += s.imageSize;
                end = s.offset + s.bytes;
                stripBytes += s.bytes;
            }
            if(stripBytes + restSize != p->_size || restSize / 1032 > restPacked) // more than zlib can do
                return nullptr;
            p->_rest.resize(restSize);
            uLongf got = static_cast<uLongf>(restSize);
            std::uint8_t none = 0;
            const int r = uncompress(restSize ? p->_rest.data() : &none, &got, data + rest, static_cast<uLong>(restPacked));
            if(restSize && (r != Z_OK || got != restSize))
                return nullptr;
            p->_file = std::move(file);
            file = std::vector<std::uint8_t>();
            return p;
        }
        size_t size() const override { return _size; }
        bool read(size_t at, size_t size, std::uint8_t *out) const override {
            if(at > _size || size > _size - at)
                return false;
            const size_t end = at + size;
            // what lies between the textures
            size_t from = 0, kept = 0;
            for(size_t i = 0; i <= _strips.size() && from < end; ++i) {
                const size_t to = i < _strips.size() ? _strips[i].offset : _size;
                const size_t a = std::max(from, at), b = std::min(to, end);
                if(a < b)
                    std::memcpy(out + (a - at), _rest.data() + kept + (a - from), b - a);
                kept += to - from;
                from = i < _strips.size() ? to + _strips[i].bytes : to;
            }
            std::vector<const Strip *> wanted;
            for(const Strip &s : _strips) {
                if(s.offset < end && s.offset + s.bytes > at)
                    wanted.push_back(&s);
            }
            std::atomic<size_t> next{ 0 };
            std::atomic<bool> good{ true };
            const auto work = [&]() {
                for(size_t i; good && (i = next++) < wanted.size();) {
                    const Strip &s = *wanted[i];
                    const std::uint8_t *image = _file.data() + s.image;
                    if(s.offset >= at && s.offset + s.bytes <= end) {
                        if(!decodeImage(image, s.imageSize, s.width, s.height, out + (s.offset - at)))
                            good = false;
                        continue;
                    }
                    std::vector<std::uint8_t> whole(s.bytes);
                    if(!decodeImage(image, s.imageSize, s.width, s.height, whole.data())) {
                        good = false;
                        continue;
                    }
                    const size_t a = std::max(s.offset, at), b = std::min(s.offset + s.bytes, end);
                    std::memcpy(out + (a - at), whole.data() + (a - s.offset), b - a);
                }
            };
            const size_t cores =
                std::max<size_t>(1, std::thread::hardware_concurrency());
            const size_t threads = std::min({ cores, wanted.size(), size_t{ 6 } });
            std::vector<std::thread> pool;
            try {
                for(size_t i = 1; i < threads; ++i)
                    pool.emplace_back(work);
            } catch(const std::system_error &) {
                // fewer helpers: this thread decodes what they do not
            }
            work();
            for(auto &t : pool)
                t.join();
            return good;
        }

    private:
        struct Strip {
            size_t offset, bytes, image, imageSize;
            int width, height;
        };
        std::vector<std::uint8_t> _file, _rest;
        std::vector<Strip> _strips;
        size_t _size = 0;
    };

    // The whole file again, or nothing if it is damaged.
    inline std::vector<std::uint8_t> unpack(std::vector<std::uint8_t> file) {
        const auto p = Packed::open(file);
        if(!p)
            return {};
        std::vector<std::uint8_t> raw(p->size());
        if(!p->read(0, raw.size(), raw.data()))
            return {};
        return raw;
    }

} // namespace PSB::PSBPacked
