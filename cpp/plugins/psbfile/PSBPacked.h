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

    inline std::unique_ptr<std::uint8_t[]>
    unpack(const std::uint8_t *data, size_t size, size_t &rawSizeOut) {
        struct Strip {
            size_t offset, bytes;
            int width, height;
            const std::uint8_t *image;
            size_t imageSize;
        };

        if(!isPacked(data, size) || readU32(data + 4) != 1)
            return nullptr;
        const size_t rawSize = readU32(data + 8);
        const size_t count = readU32(data + 12);
        const size_t restSize = readU32(data + 16);
        const size_t restPacked = readU32(data + 20);
        if(count > (size - kHeaderSize) / kStripSize || restSize > rawSize)
            return nullptr;
        size_t pos = kHeaderSize + count * kStripSize;
        if(restPacked > size - pos)
            return nullptr;
        const std::uint8_t *rest = data + pos;
        pos += restPacked;

        std::vector<Strip> strips(count);
        size_t end = 0, stripBytes = 0;
        for(size_t i = 0; i < count; ++i) {
            const std::uint8_t *e = data + kHeaderSize + i * kStripSize;
            const std::uint32_t w = readU32(e + 4), h = readU32(e + 8);
            Strip &s = strips[i];
            s.offset = readU32(e);
            s.imageSize = readU32(e + 12);
            if(w == 0 || h == 0 || w > kMaxSide ||
               h > kMaxSide)
                return nullptr;
            s.width = static_cast<int>(w);
            s.height = static_cast<int>(h);
            s.bytes = static_cast<size_t>(w) * h * 4;
            if(s.offset < end || s.offset > rawSize ||
               s.bytes > rawSize - s.offset || s.imageSize > size - pos)
                return nullptr;
            s.image = data + pos;
            pos += s.imageSize;
            end = s.offset + s.bytes;
            stripBytes += s.bytes;
        }
        if(stripBytes + restSize != rawSize)
            return nullptr;

        std::unique_ptr<std::uint8_t[]> raw(new std::uint8_t[rawSize]);

        // The bytes between the strips, inflated straight to their places.
        z_stream z{};
        if(inflateInit(&z) != Z_OK)
            return nullptr;
        z.next_in = const_cast<Bytef *>(rest);
        z.avail_in = static_cast<uInt>(restPacked);
        bool ok = true;
        size_t at = 0;
        for(size_t i = 0; ok && i <= count; ++i) {
            const size_t gapEnd = i < count ? strips[i].offset : rawSize;
            z.next_out = raw.get() + at;
            z.avail_out = static_cast<uInt>(gapEnd - at);
            while(z.avail_out > 0) {
                const int r = inflate(&z, Z_NO_FLUSH);
                if(r != Z_OK && !(r == Z_STREAM_END && z.avail_out == 0)) {
                    ok = false;
                    break;
                }
            }
            if(i < count)
                at = strips[i].offset + strips[i].bytes;
        }
        inflateEnd(&z);
        if(!ok)
            return nullptr;

        std::atomic<size_t> next{ 0 };
        std::atomic<bool> good{ true };
        auto work = [&]() {
            for(size_t i; good && (i = next++) < strips.size();) {
                const Strip &s = strips[i];
                if(!decodeImage(s.image, s.imageSize, s.width, s.height,
                                raw.get() + s.offset))
                    good = false;
            }
        };
        const size_t cores =
            std::max<size_t>(1, std::thread::hardware_concurrency());
        const size_t threads = std::min({ cores, count, size_t{ 6 } });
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
        if(!good)
            return nullptr;

        rawSizeOut = rawSize;
        return raw;
    }

} // namespace PSB::PSBPacked
