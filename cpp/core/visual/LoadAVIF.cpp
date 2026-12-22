#include "tjsCommHead.h"

#include <algorithm>
#include <memory>

#include "AvifDecode.h"
#include "GraphicsLoaderIntf.h"
#include "MsgIntf.h"
#include "tjsDictionary.h"

static std::unique_ptr<uint8_t[]> ReadAll(tTJSBinaryStream *src, size_t &size) {
    size = static_cast<size_t>(src->GetSize());
    std::unique_ptr<uint8_t[]> data(new uint8_t[size]);
    src->ReadBuffer(data.get(), static_cast<tjs_uint>(size));
    return data;
}

void TVPLoadAVIF(void *formatdata, void *callbackdata,
                 tTVPGraphicSizeCallback sizecallback,
                 tTVPGraphicScanLineCallback scanlinecallback,
                 tTVPMetaInfoPushCallback metainfopushcallback,
                 tTJSBinaryStream *src, tjs_int keyidx,
                 tTVPGraphicLoadMode mode) {
    if(mode == glmPalettized)
        TVPThrowExceptionMessage(
            TJS_W("AVIF does not support palettized image"));

    size_t size = 0;
    const auto data = ReadAll(src, size);
    const auto decoder = TVPAvif::open(data.get(), size, 4);
    if(!decoder)
        TVPThrowExceptionMessage(TJS_W("Invalid AVIF image"));
    const avifImage *image = decoder->image;

    const tjs_uint stride =
        sizecallback(callbackdata, image->width, image->height,
                     decoder->alphaPresent ? gpfRGBA : gpfRGB);
    auto *out = static_cast<uint8_t *>(scanlinecallback(callbackdata, 0));
    if(mode == glmNormal) {
        if(!TVPAvif::toRGBA(decoder.get(), out, stride))
            TVPThrowExceptionMessage(TJS_W("Invalid AVIF image"));
    } else { // grayscale: the luma plane
        if(avifDecoderNextImage(decoder.get()) != AVIF_RESULT_OK ||
           image->depth != 8)
            TVPThrowExceptionMessage(TJS_W("Invalid AVIF image"));
        for(uint32_t y = 0; y < image->height; ++y)
            std::copy_n(image->yuvPlanes[AVIF_CHAN_Y] +
                            static_cast<size_t>(y) *
                                image->yuvRowBytes[AVIF_CHAN_Y],
                        image->width, out + static_cast<size_t>(y) * stride);
    }
    scanlinecallback(callbackdata, -1); // image was written
}

void TVPLoadHeaderAVIF(void *formatdata, tTJSBinaryStream *src,
                       iTJSDispatch2 **dic) {
    size_t size = 0;
    const auto data = ReadAll(src, size);
    const auto decoder = TVPAvif::open(data.get(), size, 1);
    if(!decoder)
        TVPThrowExceptionMessage(TJS_W("Invalid AVIF image"));

    *dic = TJSCreateDictionaryObject();
    const auto put = [&](const tjs_char *name, tjs_int32 value) {
        tTJSVariant v(value);
        (*dic)->PropSet(TJS_MEMBERENSURE, name, nullptr, &v, *dic);
    };
    put(TJS_W("width"), static_cast<tjs_int32>(decoder->image->width));
    put(TJS_W("height"), static_cast<tjs_int32>(decoder->image->height));
    put(TJS_W("bpp"), decoder->alphaPresent ? 32 : 24);
}
