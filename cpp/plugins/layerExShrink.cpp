// Layer functions of the original PackinOne.dll (shrinkCopy) and layerExSave.dll
// that game scripts rely on: thumbnails (save data, seek bar preview, voice
// list), scaling of prerendered fonts and trimming of images.

#include "ncbind.hpp"
#include "GraphicsLoaderIntf.h"

#include <algorithm>
#include <vector>

#ifndef TJS_INTF_METHOD
#define TJS_INTF_METHOD
#endif

#define NCB_MODULE_NAME TJS_W("shrinkCopy.dll")

namespace {

tjs_int IntegerProperty(iTJSDispatch2 *layer, const tjs_char *name) {
    tTJSVariant value;
    if(TJS_FAILED(layer->PropGet(0, name, nullptr, &value, layer)))
        TVPThrowExceptionMessage(TJS_W("must be Layer."));
    return static_cast<tjs_int>(value);
}

struct LayerImage {
    tjs_uint8 *buffer = nullptr;
    tjs_int pitch = 0;
    tjs_int width = 0;
    tjs_int height = 0;

    LayerImage(iTJSDispatch2 *layer, bool write) {
        if(!layer)
            TVPThrowExceptionMessage(TJS_W("must be Layer."));
        if(!IntegerProperty(layer, TJS_W("hasImage")))
            TVPThrowExceptionMessage(TJS_W("Layer has no images."));
        width = IntegerProperty(layer, TJS_W("imageWidth"));
        height = IntegerProperty(layer, TJS_W("imageHeight"));
        tTJSVariant value;
        layer->PropGet(0,
                       write ? TJS_W("mainImageBufferForWrite")
                             : TJS_W("mainImageBuffer"),
                       nullptr, &value, layer);
        buffer = reinterpret_cast<tjs_uint8 *>(
            static_cast<tjs_intptr_t>(value.AsInteger()));
        pitch = IntegerProperty(layer, TJS_W("mainImageBufferPitch"));
        if(!buffer)
            TVPThrowExceptionMessage(TJS_W("Layer has no images."));
    }

    [[nodiscard]] tjs_uint32 *line(tjs_int y) const {
        return reinterpret_cast<tjs_uint32 *>(buffer + y * pitch);
    }
};

struct Rect {
    tjs_int x, y, w, h;
};

void Update(iTJSDispatch2 *layer, const Rect &rect) {
    tTJSVariant values[] = { rect.x, rect.y, rect.w, rect.h };
    tTJSVariant *params[] = { values, values + 1, values + 2, values + 3 };
    layer->FuncCall(0, TJS_W("update"), nullptr, nullptr, 4, params, layer);
}

tTJSVariant RectObject(const Rect &rect) {
    iTJSDispatch2 *dict = TJSCreateDictionaryObject();
    auto put = [&](const tjs_char *name, tjs_int value) {
        tTJSVariant v(value);
        dict->PropSet(TJS_MEMBERENSURE, name, nullptr, &v, dict);
    };
    put(TJS_W("x"), rect.x);
    put(TJS_W("y"), rect.y);
    put(TJS_W("w"), rect.w);
    put(TJS_W("h"), rect.h);
    tTJSVariant result(dict, dict);
    dict->Release();
    return result;
}

// How much of each source pixel a destination pixel covers.
struct Span {
    tjs_int first = 0;
    std::vector<tjs_uint32> weights;
};

constexpr tjs_int64 WeightOne = 256;

std::vector<Span> MakeSpans(tjs_int destination, tjs_int source,
                            tjs_int offset, tjs_int limit) {
    std::vector<Span> spans(destination);
    for(tjs_int i = 0; i < destination; ++i) {
        // positions in units of 1/destination source pixels
        const tjs_int64 begin = static_cast<tjs_int64>(i) * source;
        const tjs_int64 end = begin + source;
        Span &span = spans[i];
        const auto first = static_cast<tjs_int>(begin / destination);
        const auto last = static_cast<tjs_int>((end - 1) / destination);
        span.first = std::clamp(first + offset, 0, limit - 1);
        for(tjs_int p = first; p <= last; ++p) {
            if(p + offset < 0 || p + offset >= limit)
                continue;
            const tjs_int64 from =
                std::max<tjs_int64>(begin, static_cast<tjs_int64>(p) * destination);
            const tjs_int64 to = std::min<tjs_int64>(
                end, (static_cast<tjs_int64>(p) + 1) * destination);
            span.weights.push_back(static_cast<tjs_uint32>(std::max<tjs_int64>(
                1, (to - from) * WeightOne / destination)));
        }
    }
    return spans;
}

// Averages the source pixels under each destination pixel. Colors are weighted
// by alpha so that transparent pixels do not bleed into the edges.
void Shrink(const LayerImage &destination, tjs_int left, tjs_int top,
            tjs_int width, tjs_int height, const LayerImage &source,
            tjs_int sourceLeft, tjs_int sourceTop, tjs_int sourceWidth,
            tjs_int sourceHeight, iTJSDispatch2 *layer) {
    if(width <= 0 || height <= 0 || sourceWidth <= 0 || sourceHeight <= 0)
        return;
    const auto columns =
        MakeSpans(width, sourceWidth, sourceLeft, source.width);
    const auto rows = MakeSpans(height, sourceHeight, sourceTop, source.height);

    const tjs_int x0 = std::max(0, left);
    const tjs_int y0 = std::max(0, top);
    const tjs_int x1 = std::min(destination.width, left + width);
    const tjs_int y1 = std::min(destination.height, top + height);
    if(x0 >= x1 || y0 >= y1)
        return;

    // Source and destination may be the same image.
    std::vector<tjs_uint32> output(static_cast<size_t>(x1 - x0) * (y1 - y0));
    size_t index = 0;
    for(tjs_int y = y0; y < y1; ++y) {
        const Span &row = rows[y - top];
        for(tjs_int x = x0; x < x1; ++x, ++index) {
            const Span &column = columns[x - left];
            tjs_uint64 total = 0, alpha = 0;
            tjs_uint64 color[3] = {}, plain[3] = {};
            for(size_t j = 0; j < row.weights.size(); ++j) {
                const tjs_uint32 *in =
                    source.line(row.first + static_cast<tjs_int>(j)) + column.first;
                for(const tjs_uint32 columnWeight : column.weights) {
                    const tjs_uint32 pixel = *in++;
                    const tjs_uint64 weight =
                        static_cast<tjs_uint64>(row.weights[j]) * columnWeight;
                    const tjs_uint64 opaque = weight * (pixel >> 24);
                    total += weight;
                    alpha += opaque;
                    for(int c = 0; c < 3; ++c) {
                        const tjs_uint32 value = (pixel >> (c * 8)) & 0xff;
                        color[c] += opaque * value;
                        plain[c] += weight * value;
                    }
                }
            }
            if(!total)
                continue;
            tjs_uint32 pixel =
                static_cast<tjs_uint32>((alpha + total / 2) / total) << 24;
            for(int c = 0; c < 3; ++c) {
                const tjs_uint64 value = alpha
                    ? (color[c] + alpha / 2) / alpha
                    : (plain[c] + total / 2) / total;
                pixel |= static_cast<tjs_uint32>(value) << (c * 8);
            }
            output[index] = pixel;
        }
    }

    index = 0;
    for(tjs_int y = y0; y < y1; ++y) {
        std::copy_n(output.data() + index, x1 - x0, destination.line(y) + x0);
        index += x1 - x0;
    }
    Update(layer, { x0, y0, x1 - x0, y1 - y0 });
}

// The smallest rectangle containing all pixels for which test(x, y) is true.
template <typename Test>
bool BoundingBox(tjs_int width, tjs_int height, Test &&test, Rect &result) {
    tjs_int left = width, top = height, right = -1, bottom = -1;
    for(tjs_int y = 0; y < height; ++y) {
        for(tjs_int x = 0; x < width; ++x) {
            if(!test(x, y))
                continue;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = y;
        }
    }
    if(right < 0)
        return false;
    result = { left, top, right - left + 1, bottom - top + 1 };
    return true;
}

} // namespace

struct layerExShrink {
    // shrinkCopy(dleft, dtop, dwidth, dheight, src, sleft, stop, swidth, sheight)
    static tjs_error TJS_INTF_METHOD shrinkCopy(tTJSVariant *, tjs_int count,
                                                tTJSVariant **param,
                                                iTJSDispatch2 *layer) {
        if(count < 9)
            return TJS_E_BADPARAMCOUNT;
        auto integer = [&](int i) { return static_cast<tjs_int>(*param[i]); };
        // Asking for write access may replace the buffer, so do it first.
        const LayerImage destination(layer, true);
        const LayerImage source(param[4]->AsObjectNoAddRef(), false);
        Shrink(destination, integer(0), integer(1), integer(2), integer(3),
               source, integer(5), integer(6), integer(7), integer(8), layer);
        return TJS_S_OK;
    }

    // shrinkCopyFast(src, xshrink, yshrink = xshrink): the image becomes the
    // source divided by whole numbers.
    static tjs_error TJS_INTF_METHOD shrinkCopyFast(tTJSVariant *, tjs_int count,
                                                    tTJSVariant **param,
                                                    iTJSDispatch2 *layer) {
        if(count < 2)
            return TJS_E_BADPARAMCOUNT;
        const auto xshrink = static_cast<tjs_int>(*param[1]);
        const tjs_int yshrink = count > 2 && param[2]->Type() != tvtVoid
            ? static_cast<tjs_int>(*param[2])
            : xshrink;
        if(xshrink <= 0 || yshrink <= 0)
            return TJS_E_INVALIDPARAM;

        iTJSDispatch2 *sourceLayer = param[0]->AsObjectNoAddRef();
        if(!sourceLayer || sourceLayer == layer)
            return TJS_E_INVALIDPARAM;
        const tjs_int sourceWidth = IntegerProperty(sourceLayer, TJS_W("imageWidth"));
        const tjs_int sourceHeight = IntegerProperty(sourceLayer, TJS_W("imageHeight"));
        const tjs_int width = (sourceWidth + xshrink - 1) / xshrink;
        const tjs_int height = (sourceHeight + yshrink - 1) / yshrink;
        tTJSVariant size[] = { width, height };
        tTJSVariant *params[] = { size, size + 1 };
        const tjs_error error = layer->FuncCall(0, TJS_W("setImageSize"), nullptr,
                                                nullptr, 2, params, layer);
        if(TJS_FAILED(error))
            return error;

        const LayerImage destination(layer, true);
        const LayerImage source(sourceLayer, false);
        Shrink(destination, 0, 0, width, height, source, 0, 0, width * xshrink,
               height * yshrink, layer);
        return TJS_S_OK;
    }
};

NCB_ATTACH_CLASS(layerExShrink, Layer) {
    RawCallback("shrinkCopy", &Class::shrinkCopy, 0);
    RawCallback("shrinkCopyFast", &Class::shrinkCopyFast, 0);
}

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_W("layerExSave.dll")

struct layerExSaveImage {
    // The area that is not fully transparent, or void.
    static tjs_error TJS_INTF_METHOD getCropRect(tTJSVariant *result, tjs_int,
                                                 tTJSVariant **,
                                                 iTJSDispatch2 *layer) {
        const LayerImage image(layer, false);
        Rect rect{};
        const bool found = BoundingBox(
            image.width, image.height,
            [&](tjs_int x, tjs_int y) { return (image.line(y)[x] >> 24) != 0; },
            rect);
        if(result)
            *result = found ? RectObject(rect) : tTJSVariant();
        return TJS_S_OK;
    }

    // The same for pixels that are not completely zero.
    static tjs_error TJS_INTF_METHOD getCropRectZero(tTJSVariant *result, tjs_int,
                                                     tTJSVariant **,
                                                     iTJSDispatch2 *layer) {
        const LayerImage image(layer, false);
        Rect rect{};
        const bool found = BoundingBox(
            image.width, image.height,
            [&](tjs_int x, tjs_int y) { return image.line(y)[x] != 0; }, rect);
        if(result)
            *result = found ? RectObject(rect) : tTJSVariant();
        return TJS_S_OK;
    }

    // The area that differs from another image of the same size, or void.
    static tjs_error TJS_INTF_METHOD getDiffRect(tTJSVariant *result,
                                                 tjs_int count,
                                                 tTJSVariant **param,
                                                 iTJSDispatch2 *layer) {
        if(count < 1)
            return TJS_E_BADPARAMCOUNT;
        const LayerImage image(layer, false);
        const LayerImage base(param[0]->AsObjectNoAddRef(), false);
        if(image.width != base.width || image.height != base.height)
            TVPThrowExceptionMessage(TJS_W("different layer size."));
        Rect rect{};
        const bool found = BoundingBox(
            image.width, image.height,
            [&](tjs_int x, tjs_int y) {
                const tjs_uint32 a = image.line(y)[x], b = base.line(y)[x];
                // the color of transparent pixels is irrelevant
                return a != b && ((a | b) >> 24) != 0;
            },
            rect);
        if(result)
            *result = found ? RectObject(rect) : tTJSVariant();
        return TJS_S_OK;
    }

    // Clears the color of fully transparent pixels.
    static tjs_error TJS_INTF_METHOD clearAlpha(tTJSVariant *, tjs_int count,
                                                tTJSVariant **param,
                                                iTJSDispatch2 *layer) {
        const tjs_uint32 threshold = count > 0 && param[0]->Type() != tvtVoid
            ? static_cast<tjs_uint32>(static_cast<tjs_int>(*param[0]))
            : 0;
        const tjs_uint32 fill = count > 1 && param[1]->Type() != tvtVoid
            ? static_cast<tjs_uint32>(param[1]->AsInteger())
            : 0;
        const LayerImage image(layer, true);
        for(tjs_int y = 0; y < image.height; ++y) {
            tjs_uint32 *line = image.line(y);
            std::replace_if(
                line, line + image.width,
                [&](tjs_uint32 pixel) { return (pixel >> 24) <= threshold; }, fill);
        }
        Update(layer, { 0, 0, image.width, image.height });
        return TJS_S_OK;
    }

    // Uses the blue channel of another image as alpha.
    static tjs_error TJS_INTF_METHOD copyBlueToAlpha(tTJSVariant *, tjs_int count,
                                                     tTJSVariant **param,
                                                     iTJSDispatch2 *layer) {
        if(count < 1)
            return TJS_E_BADPARAMCOUNT;
        const LayerImage image(layer, true);
        const LayerImage source(param[0]->AsObjectNoAddRef(), false);
        const tjs_int width = std::min(image.width, source.width);
        const tjs_int height = std::min(image.height, source.height);
        for(tjs_int y = 0; y < height; ++y) {
            tjs_uint32 *out = image.line(y);
            const tjs_uint32 *in = source.line(y);
            for(tjs_int x = 0; x < width; ++x)
                out[x] = (out[x] & 0x00ffffff) | (in[x] << 24);
        }
        Update(layer, { 0, 0, width, height });
        return TJS_S_OK;
    }

    // Extends the color of visible pixels into the transparent area around
    // them, one pixel per level.
    static tjs_error TJS_INTF_METHOD oozeColor(tTJSVariant *, tjs_int count,
                                               tTJSVariant **param,
                                               iTJSDispatch2 *layer) {
        if(count < 1)
            return TJS_E_BADPARAMCOUNT;
        const auto levels = static_cast<tjs_int>(*param[0]);
        const LayerImage image(layer, true);
        const tjs_int width = image.width, height = image.height;
        std::vector<tjs_uint8> filled(static_cast<size_t>(width) * height);
        for(tjs_int y = 0; y < height; ++y) {
            for(tjs_int x = 0; x < width; ++x)
                filled[static_cast<size_t>(y) * width + x] =
                    (image.line(y)[x] >> 24) != 0;
        }
        std::vector<size_t> added;
        for(tjs_int level = 0; level < levels; ++level) {
            added.clear();
            for(tjs_int y = 0; y < height; ++y) {
                for(tjs_int x = 0; x < width; ++x) {
                    const size_t at = static_cast<size_t>(y) * width + x;
                    if(filled[at])
                        continue;
                    tjs_uint32 sum[3] = {}, neighbors = 0;
                    auto add = [&](tjs_int nx, tjs_int ny) {
                        if(nx < 0 || ny < 0 || nx >= width || ny >= height ||
                           !filled[static_cast<size_t>(ny) * width + nx])
                            return;
                        const tjs_uint32 pixel = image.line(ny)[nx];
                        for(int c = 0; c < 3; ++c)
                            sum[c] += (pixel >> (c * 8)) & 0xff;
                        ++neighbors;
                    };
                    add(x - 1, y);
                    add(x + 1, y);
                    add(x, y - 1);
                    add(x, y + 1);
                    if(!neighbors)
                        continue;
                    tjs_uint32 &pixel = image.line(y)[x];
                    pixel &= 0xff000000;
                    for(int c = 0; c < 3; ++c)
                        pixel |= (sum[c] / neighbors) << (c * 8);
                    added.push_back(at);
                }
            }
            if(added.empty())
                break;
            for(const size_t at : added)
                filled[at] = 1;
        }
        Update(layer, { 0, 0, width, height });
        return TJS_S_OK;
    }

    static tjs_error Save(const tjs_char *type, tjs_int count, tTJSVariant **param,
                          iTJSDispatch2 *layer) {
        if(count < 1)
            return TJS_E_BADPARAMCOUNT;
        tTJSVariant format(type);
        tTJSVariant *params[] = { param[0], &format };
        return layer->FuncCall(0, TJS_W("saveLayerImage"), nullptr, nullptr, 2,
                               params, layer);
    }

    static tjs_error TJS_INTF_METHOD saveLayerImagePng(tTJSVariant *,
                                                       tjs_int count,
                                                       tTJSVariant **param,
                                                       iTJSDispatch2 *layer) {
        return Save(TJS_W("png"), count, param, layer);
    }

    static tjs_error TJS_INTF_METHOD saveLayerImageTlg5(tTJSVariant *,
                                                        tjs_int count,
                                                        tTJSVariant **param,
                                                        iTJSDispatch2 *layer) {
        return Save(TJS_W("tlg5"), count, param, layer);
    }
};

NCB_ATTACH_CLASS(layerExSaveImage, Layer) {
    RawCallback("getCropRect", &Class::getCropRect, 0);
    RawCallback("getCropRectZero", &Class::getCropRectZero, 0);
    RawCallback("getDiffRect", &Class::getDiffRect, 0);
    RawCallback("clearAlpha", &Class::clearAlpha, 0);
    RawCallback("copyBlueToAlpha", &Class::copyBlueToAlpha, 0);
    RawCallback("oozeColor", &Class::oozeColor, 0);
    RawCallback("saveLayerImagePng", &Class::saveLayerImagePng, 0);
    RawCallback("saveLayerImageTlg5", &Class::saveLayerImageTlg5, 0);
}
