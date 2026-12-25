//
// Pictures of model files for scripts, as emoteplayer.dll gives them: Motion.ObjSource,
// Motion.SourceCache with the same methods of Motion.ResourceManager, and
// Motion.doAlphaMaskOperation. The player itself draws with textures and does not need them.
//
#pragma once

#include <algorithm>
#include <array>
#include <list>
#include <memory>
#include <string>
#include <vector>

#include "LayerAccess.h"
#include "TexturePixels.h"

namespace motion {

    // One picture of a file. Without a picture of this name: 32 x 32 with the origin in the middle.
    class ObjSource {
    public:
        ObjSource() = default;
        ObjSource(std::shared_ptr<PSB::PSBFile> file, const std::string &group, const std::string &name) : _file(std::move(file)), _group(group), _name(name) {
            const auto icon = _file->getStructure()->root()["source"][group.c_str()]["icon"][name.c_str()];
            if(icon.type() != core::PsbValue::Dict) return;
            _known = true;
            const auto whole = [&](const char *key) { return static_cast<tjs_int>(static_cast<int64_t>(icon.number(key))); };
            _originX = whole("originX"), _originY = whole("originY");
            _width = whole("width"), _height = whole("height");
            _left = whole("left"), _top = whole("top");
        }
        const std::shared_ptr<PSB::PSBFile> &file() const { return _file; }
        std::string path() const { return "src/" + _group + "/" + _name; }
        tjs_int getOriginX() const { return _originX; }
        tjs_int getOriginY() const { return _originY; }
        tjs_int getWidth() const { return _width; }
        tjs_int getHeight() const { return _height; }
        tTJSVariant getClip() const { return _clip; }
        void setClip(tTJSVariant v) { _clip = v; }

        // 0x100619d0: the layer gets the size and the pixels of the picture
        void drawLayer(iTJSDispatch2 *layer) const {
            if(!_known || !layer) return;
            tTJSVariant size[2] = { tTJSVariant(_width), tTJSVariant(_height) }, *p[2] = { &size[0], &size[1] };
            layer->FuncCall(0, TJS_W("setSize"), nullptr, nullptr, 2, p, layer);
            tTJSNI_BaseLayer *base = nullptr;
            if(TJS_FAILED(layer->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID, (iTJSNativeInstance **)&base)) || !base ||
               !base->MainImage) return;
            auto texture = TexturePixels::own(*_file, _group, _name);
            const bool own = texture.resource != nullptr;
            if(!own) texture = TexturePixels::shared(*_file, _group);
            if(const uint8_t *blocks = texture.astc()) {
                const int x = own ? 0 : _left, y = own ? 0 : _top;
                const tTVPRect to(0, 0, std::min({ _width, texture.width - x, static_cast<tjs_int>(base->MainImage->GetWidth()) }),
                                  std::min({ _height, texture.height - y, static_cast<tjs_int>(base->MainImage->GetHeight()) }));
                if(to.right > 0 && to.bottom > 0 && EmoteGpuCompositor::fromAstc(base->MainImage, to, blocks, texture.width, texture.height, x, y, false)) {
                    base->SetImageModified(true);
                    base->Update(tTVPRect(0, 0, _width, _height));
                }
                return;
            }
            std::vector<uint8_t> keep;
            const uint8_t *from = texture.bytes(keep);
            if(!from) return;
            const int red = texture.redFirst() ? 0 : 2;
            const int _left = own ? 0 : this->_left, _top = own ? 0 : this->_top;
            const int w = std::min({ _width, texture.width - _left, static_cast<tjs_int>(base->MainImage->GetWidth()) });
            const int h = std::min({ _height, texture.height - _top, static_cast<tjs_int>(base->MainImage->GetHeight()) });
            for(int y = 0; y < h; ++y) {
                const uint8_t *s = from + (static_cast<size_t>(_top + y) * texture.width + _left) * 4;
                auto *d = reinterpret_cast<uint8_t *>(base->MainImage->GetScanLineForWrite(y));
                for(int x = 0; x < w; ++x, s += 4, d += 4) { // here red is the first
                    d[0] = s[red], d[1] = s[1], d[2] = s[2 - red], d[3] = s[3];
                }
            }
            base->SetImageModified(true);
            base->Update(tTVPRect(0, 0, _width, _height));
        }

    private:
        std::shared_ptr<PSB::PSBFile> _file;
        std::string _group, _name;
        bool _known = false;
        tjs_int _originX = 16, _originY = 16, _width = 32, _height = 32, _left = 0, _top = 0;
        tTJSVariant _clip;
    };

    // 0x10062ab0: layers with pictures in the colours of their corners, the least used go first.
    class SourceCache {
    public:
        SourceCache() = default;
        SourceCache(iTJSDispatch2 *window, tjs_int bytes) : _window(window, window), _limit(static_cast<size_t>(std::max<tjs_int>(0, bytes))) {}
        ~SourceCache() { clearCache(); }
        SourceCache(const SourceCache &) = delete;
        SourceCache &operator=(const SourceCache &) = delete;

        tTJSVariant getBufLayer() {
            if(_buffer.Type() != tvtObject) _buffer = newLayer();
            return _buffer;
        }
        void clearCache() {
            for(auto &e : _entries) drop(e);
            _entries.clear();
            _bytes = 0;
        }
        // item: key, src, blendMode, opacity and color, as getCommandList() gives them
        tTJSVariant loadSource(tTJSVariant source, tTJSVariant item) {
            iTJSDispatch2 *from = source.Type() == tvtObject ? source.AsObjectNoAddRef() : nullptr;
            iTJSDispatch2 *dict = item.Type() == tvtObject ? item.AsObjectNoAddRef() : nullptr;
            if(!from || !dict) return tTJSVariant();
            const auto look = [dict](const tjs_char *name) {
                tTJSVariant v;
                dict->PropGet(0, name, nullptr, &v, dict);
                return v;
            };
            Entry want;
            want.key = ttstr(look(TJS_W("key")));
            want.src = ttstr(look(TJS_W("src")));
            want.blend = static_cast<uint32_t>(look(TJS_W("blendMode")).AsInteger());
            const uint32_t mode = want.blend & 0xFF0F;
            if(mode == 1 || mode == 5) want.opacity = static_cast<int>(look(TJS_W("opacity")).AsInteger());
            want.color.fill((want.blend & 0xF0) ? 0xFF808080u : 0xFFFFFFFFu);
            if(const tTJSVariant colors = look(TJS_W("color")); colors.Type() == tvtObject && colors.AsObjectNoAddRef()) {
                for(int i = 0; i < 4; ++i) {
                    tTJSVariant v;
                    colors.AsObjectNoAddRef()->PropGetByNum(0, i, &v, colors.AsObjectNoAddRef());
                    want.color[i] = static_cast<uint32_t>(v.AsInteger());
                }
            }
            for(auto it = _entries.begin(); it != _entries.end(); ++it) {
                if(it->key != want.key || it->src != want.src || it->blend != want.blend || it->opacity != want.opacity) continue;
                _entries.splice(_entries.begin(), _entries, it);
                if(it->color != want.color) {
                    it->color = want.color;
                    paint(*it, from);
                }
                return it->layer;
            }
            while(_bytes > _limit && !_entries.empty()) {
                drop(_entries.back());
                _entries.pop_back();
            }
            want.layer = newLayer();
            if(want.layer.Type() != tvtObject) return want.layer;
            paint(want, from);
            _entries.push_front(want);
            return want.layer;
        }

    private:
        struct Entry {
            ttstr key, src;
            uint32_t blend = 0;
            int opacity = 0;
            std::array<uint32_t, 4> color{};
            tTJSVariant layer;
            size_t bytes = 0;
        };
        void drop(Entry &e) {
            _bytes -= std::min(_bytes, e.bytes);
            if(e.layer.Type() == tvtObject && e.layer.AsObjectNoAddRef()) e.layer.AsObjectNoAddRef()->Invalidate(0, nullptr, nullptr, e.layer.AsObjectNoAddRef());
        }
        tTJSVariant newLayer() const {
            iTJSDispatch2 *window = _window.Type() == tvtObject ? _window.AsObjectNoAddRef() : nullptr, *global = TVPGetScriptDispatch(), *made = nullptr;
            if(!global) return tTJSVariant();
            tTJSVariant cls, parent;
            global->PropGet(0, TJS_W("Layer"), nullptr, &cls, global);
            global->Release();
            if(!window || cls.Type() != tvtObject || !cls.AsObjectNoAddRef()) return tTJSVariant();
            window->PropGet(0, TJS_W("primaryLayer"), nullptr, &parent, window);
            tTJSVariant win = _window, *p[2] = { &win, &parent };
            if(TJS_FAILED(cls.AsObjectNoAddRef()->CreateNew(0, nullptr, nullptr, &made, 2, p, cls.AsObjectNoAddRef())) || !made) return tTJSVariant();
            return script::take(made);
        }
        // 0x10062480 and 0x10025950
        void paint(Entry &e, iTJSDispatch2 *source) {
            iTJSDispatch2 *layer = e.layer.AsObjectNoAddRef();
            tTJSVariant argument(layer, layer), *p = &argument;
            source->FuncCall(0, TJS_W("drawLayer"), nullptr, nullptr, 1, &p, source);
            const auto size = [layer](const tjs_char *name) {
                tTJSVariant v;
                layer->PropGet(0, name, nullptr, &v, layer);
                return static_cast<int>(v.AsInteger());
            };
            const int width = size(TJS_W("width")), height = size(TJS_W("height"));
            _bytes -= std::min(_bytes, e.bytes);
            _bytes += e.bytes = static_cast<size_t>(width) * height * 4;
            tTJSNI_BaseLayer *base = nullptr;
            if(TJS_FAILED(layer->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID, (iTJSNativeInstance **)&base)) || !base || !base->MainImage)
                return;
            const int64_t neutral = (e.blend & 0xF0) == 0x10 ? 0x80 : 0xFF;
            const uint32_t mode = e.blend & 0xFF0F, same = neutral == 0x80 ? 0xFF808080u : 0xFFFFFFFFu;
            const bool plain = std::all_of(e.color.begin(), e.color.end(), [same](uint32_t c) { return c == same; });
            if(plain && mode != 1 && mode != 2 && mode != 5) return;
            const int w = std::max(1, width - 1), h = std::max(1, height - 1);
            const int columns = std::min<int>(width, base->MainImage->GetWidth()), rows = std::min<int>(height, base->MainImage->GetHeight());
            for(int y = 0; y < rows; ++y) {
                auto *row = reinterpret_cast<uint8_t *>(base->MainImage->GetScanLineForWrite(y));
                for(int x = 0; x < columns; ++x, row += 4) {
                    for(int c = 0; c < 4 && !plain; ++c) { // red, green, blue, alpha
                        const int shift = c == 3 ? 24 : 16 - 8 * c;
                        const auto at = [&](size_t k) { return static_cast<int64_t>(e.color[k] >> shift & 0xFF); };
                        const int64_t l = ((h - y) * at(0) + y * at(3)) / h, r = ((h - y) * at(1) + y * at(2)) / h, v = ((w - x) * l + x * r) / w;
                        row[c] = static_cast<uint8_t>(std::min<int64_t>(255, row[c] * v / (c == 3 ? 255 : neutral)));
                    }
                    if(mode == 2) {
                        for(int c = 0; c < 3; ++c) row[c] = static_cast<uint8_t>(row[c] ? 255 - row[c] : 0); // as adjustGamma does it
                    } else if(mode == 1 || mode == 5) { // on black or on white
                        const int a = (row[3] * e.opacity + 127) / 255, ground = mode == 5 ? 255 : 0;
                        for(int c = 0; c < 3 && a < 255; ++c) row[c] = static_cast<uint8_t>(ground + ((row[c] - ground) * a >> 8));
                        row[3] = 255;
                    }
                }
            }
            base->SetImageModified(true);
            base->Update(tTVPRect(0, 0, width, height));
        }

        tTJSVariant _window, _buffer;
        size_t _limit = 0, _bytes = 0;
        std::list<Entry> _entries;
    };

    namespace script {
        // 0x100268b0: (layer, left, top, mask, mask left, mask top, width, height, threshold, mode, operation).
        // mode 0: a pixel of the mask counts from the threshold on, 1: as much as its alpha.
        // operation 1: keeps what is inside, 2: what is outside, 5 and 6: adds the mask.
        inline tjs_error alphaMask(tjs_int count, tTJSVariant **p) {
            if(count < 11) return TJS_E_BADPARAMCOUNT;
            const auto layerOf = [](const tTJSVariant &v) {
                tTJSNI_BaseLayer *base = nullptr;
                if(v.Type() == tvtObject && v.AsObjectNoAddRef())
                    v.AsObjectNoAddRef()->NativeInstanceSupport(TJS_NIS_GETINSTANCE, tTJSNC_Layer::ClassID, (iTJSNativeInstance **)&base);
                return base && base->MainImage ? base : nullptr;
            };
            tTJSNI_BaseLayer *to = layerOf(*p[0]), *mask = layerOf(*p[3]);
            if(!to || !mask) return TJS_E_INVALIDPARAM;
            const auto n = [p](int i) { return static_cast<int>(p[i]->AsInteger()); };
            int x = n(1), y = n(2), sx = n(4), sy = n(5), w = n(6), h = n(7);
            const int threshold = n(8), mode = n(9), operation = n(10);
            const tTVPRect clip = to->GetClip();
            if(x < clip.left) sx += clip.left - x, w -= clip.left - x, x = clip.left;
            if(y < clip.top) sy += clip.top - y, h -= clip.top - y, y = clip.top;
            w = std::min<int>(w, clip.right - x), h = std::min<int>(h, clip.bottom - y);
            const int maskWidth = mask->MainImage->GetWidth(), maskHeight = mask->MainImage->GetHeight();
            if(operation == 1) { // nothing is left around it
                const tTVPRect in(x, y, x + std::max(0, w), y + std::max(0, h));
                for(tjs_int row = clip.top; row < clip.bottom; ++row) {
                    auto *d = reinterpret_cast<uint32_t *>(to->MainImage->GetScanLineForWrite(row));
                    for(tjs_int column = clip.left; column < clip.right; ++column) {
                        if(w <= 0 || h <= 0 || row < in.top || row >= in.bottom || column < in.left || column >= in.right) d[column] = 0;
                    }
                }
            }
            for(int row = 0; row < h; ++row) {
                if(sy + row < 0 || sy + row >= maskHeight) continue;
                auto *d = reinterpret_cast<uint8_t *>(to->MainImage->GetScanLineForWrite(y + row)) + x * 4 + 3;
                const auto *s = reinterpret_cast<const uint8_t *>(mask->MainImage->GetScanLine(sy + row)) + 3;
                for(int column = 0; column < w; ++column, d += 4) {
                    if(sx + column < 0 || sx + column >= maskWidth) continue;
                    const int m = s[(sx + column) * 4];
                    if(mode == 0) {
                        if(operation == 1 && m < threshold) *d = 0;
                        if(operation == 2 && m >= threshold) *d = 0;
                        if((operation == 5 || operation == 6) && m >= threshold) *d = 255;
                    } else if(mode == 1) {
                        if(operation == 1) *d = static_cast<uint8_t>(m * *d / 255);
                        if(operation == 2) *d = static_cast<uint8_t>((255 - m) * *d / 255);
                        if(operation == 5 || operation == 6) *d = static_cast<uint8_t>(((255 - m) * *d + m * 255) / 255);
                    }
                }
            }
            to->SetImageModified(true);
            to->Update(clip);
            return TJS_S_OK;
        }
    } // namespace script

} // namespace motion
