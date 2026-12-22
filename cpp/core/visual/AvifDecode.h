//
// Decoding of one AVIF picture to RGBA8, shared by the graphic loader and the
// packed PSB reader.
//
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>

#include <avif/avif.h>

namespace TVPAvif {

    inline bool isAvif(const uint8_t *data, size_t size) {
        return size >= 12 && std::memcmp(data + 4, "ftypavif", 8) == 0;
    }

    struct Deleter {
        void operator()(avifDecoder *d) const { avifDecoderDestroy(d); }
    };
    using Decoder = std::unique_ptr<avifDecoder, Deleter>;

    // Reads the headers; "data" has to stay valid while the decoder is used.
    inline Decoder open(const uint8_t *data, size_t size, int threads) {
        Decoder d(avifDecoderCreate());
        if(!d)
            return nullptr;
        d->maxThreads = threads;
        d->ignoreExif = d->ignoreXMP = AVIF_TRUE;
        if(avifDecoderSetIOMemory(d.get(), data, size) != AVIF_RESULT_OK ||
           avifDecoderParse(d.get()) != AVIF_RESULT_OK)
            return nullptr;
        return d;
    }

    inline bool toRGBA(avifDecoder *d, uint8_t *out, uint32_t stride) {
        if(avifDecoderNextImage(d) != AVIF_RESULT_OK)
            return false;
        avifRGBImage rgb;
        avifRGBImageSetDefaults(&rgb, d->image);
        rgb.format = AVIF_RGB_FORMAT_RGBA;
        rgb.depth = 8;
        rgb.pixels = out;
        rgb.rowBytes = stride;
        return avifImageYUVToRGB(d->image, &rgb) == AVIF_RESULT_OK;
    }

} // namespace TVPAvif
