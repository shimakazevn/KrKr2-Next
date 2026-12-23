// The mesh functions that emoteplayer.dll gives to Layer: meshCopy, operateMesh, bezierPatchCopy,
// operateBezierPatch and the frames of a mesh. Pictures are drawn by the processor into the image
// of the layer, two triangles for a cell; the rows by the same functions as Layer.operateAffine.
// The numbers in comments are addresses of the original. The motions of this port do not use this.
#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include "PlayerView.h"
#include "visual/tvpgl.h"

namespace motion::script {

    class MeshPainter {
    public:
        // face as at 0x100aac40: 0 with alpha, 1 opaque, 4 additive alpha
        MeshPainter(iTJSDispatch2 *layer, iTJSDispatch2 *source) : _layer(layer), _source(source) {
            const int face = number(layer, TJS_W("face")), type = number(layer, TJS_W("type"));
            _face = face != 0x80 ? face : type == 0xC ? 4 : type == 2 || (type >= 0xD && type <= 0x1C) ? 0 : 1;
        }
        int face() const { return _face; }
        static int number(iTJSDispatch2 *object, const tjs_char *name) {
            tTJSVariant v;
            const tjs_error error = object->PropGet(0, name, nullptr, &v, object);
            if(TJS_FAILED(error)) TJSThrowFrom_tjs_error(error, name);
            return static_cast<int>(v.AsInteger());
        }

        // 0x100aadd0: how an operation mode of Kirikiri draws on this face; -1 not at all
        int methodOf(int mode) const {
            const auto by = [this](int alpha, int additive, int opaque) { return _face == 0 ? alpha : _face == 4 ? additive : _face == 1 ? opaque : -1; };
            if(mode == 1) return by(1, 0xF, 0);
            if(mode == 2) return by(3, 0xE, 2);
            if(mode == 0xC) return by(0xD, 0xC, 0xB);
            return mode >= 3 && mode <= 0x1C && mode != 6 && mode != 7 ? 0x100 : -1; // drawn by no mesh, 0x100b8a80
        }

        // 0x100ab310. vertices: (divX + 1) * (divY + 1) points, row by row
        void draw(int left, int top, int width, int height, const std::vector<MotionPoint> &vertices, int divX, int divY, int method,
                  int opacity, bool holdAlpha, int stretch) {
            if(divX < 1 || divY < 1 || vertices.size() < static_cast<size_t>(divX + 1) * (divY + 1)) return;
            _method = method;
            _opacity = opacity;
            _holdAlpha = holdAlpha;
            _smooth = (stretch & 0xF) != 0;
            _toWidth = number(_layer, TJS_W("width"));
            _toHeight = number(_layer, TJS_W("height"));
            const int cl = number(_layer, TJS_W("clipLeft")), ct = number(_layer, TJS_W("clipTop"));
            _clip = { cl, ct, cl + number(_layer, TJS_W("clipWidth")), ct + number(_layer, TJS_W("clipHeight")) };
            _fromWidth = number(_source, TJS_W("width"));
            _fromHeight = number(_source, TJS_W("height"));
            if(_fromWidth <= 0 || _fromHeight <= 0) return;
            const auto *from = reinterpret_cast<const tjs_uint8 *>(address(_source, TJS_W("mainImageBuffer")));
            _fromPitch = number(_source, TJS_W("mainImageBufferPitch"));

            // 0x100a7830: a rectangle beyond the picture shows it again and again
            const auto wrap = [](int &at, int size) { at -= static_cast<int>(std::floor(static_cast<double>(at) / size)) * size; };
            wrap(left, _fromWidth);
            wrap(top, _fromHeight);
            const int across = (width + left - 1 + _fromWidth) / _fromWidth, down = (_fromHeight - 1 + height + top) / _fromHeight;
            std::vector<tjs_uint32> tiled;
            if(across > 1 || down > 1) {
                const int w = _fromWidth * across, h = _fromHeight * down;
                tiled.resize(static_cast<size_t>(w) * h);
                for(int y = 0; y < h; ++y) {
                    const auto *row = reinterpret_cast<const tjs_uint32 *>(from + static_cast<std::ptrdiff_t>(y % _fromHeight) * _fromPitch);
                    for(int x = 0; x < w; x += _fromWidth) std::copy(row, row + _fromWidth, &tiled[static_cast<size_t>(y) * w + x]);
                }
                from = reinterpret_cast<const tjs_uint8 *>(tiled.data());
                _fromWidth = w, _fromHeight = h, _fromPitch = w * 4;
            }
            _from = from;
            _part = { left, top, std::min(left + width, _fromWidth), std::min(top + height, _fromHeight) };
            _to = reinterpret_cast<tjs_uint8 *>(address(_layer, TJS_W("mainImageBufferForWrite")));
            _toPitch = number(_layer, TJS_W("mainImageBufferPitch"));
            if(!_from || !_to) return;

            double box[4] = { 1e30, 1e30, -1e30, -1e30 };
            for(int j = 0; j < divY; ++j) {
                for(int i = 0; i < divX; ++i) {
                    const auto &at = [&](int x, int y) -> const MotionPoint & { return vertices[static_cast<size_t>(j + y) * (divX + 1) + i + x]; };
                    const MotionPoint p[4] = { at(0, 0), at(1, 0), at(0, 1), at(1, 1) };
                    double l = p[0].x, t = p[0].y, r = l, b = t;
                    for(const auto &q : p) l = std::min(l, q.x), r = std::max(r, q.x), t = std::min(t, q.y), b = std::max(b, q.y);
                    if(!(l < _clip.right && r + 1.0 > _clip.left && t < _clip.bottom && b + 1.0 > _clip.top)) continue;
                    if(std::max({ std::abs(l), std::abs(r), std::abs(t), std::abs(b) }) > 32000.0) continue; // 16.16 cannot hold it
                    box[0] = std::min(box[0], l), box[1] = std::min(box[1], t), box[2] = std::max(box[2], r), box[3] = std::max(box[3], b);
                    const double s[4] = { static_cast<double>(i) * width / divX + left, static_cast<double>(j) * height / divY + top,
                                          static_cast<double>(i + 1) * width / divX + left, static_cast<double>(j + 1) * height / divY + top };
                    triangle(s, p, true);
                    triangle(s, p, false);
                }
            }
            if(box[0] > box[2]) return;
            const int l = static_cast<int>(box[0]), t = static_cast<int>(box[1]);
            tTJSVariant v[4] = { whole(l), whole(t), whole(static_cast<int>(box[2] + 1.0) - l), whole(static_cast<int>(box[3] + 1.0) - t) };
            tTJSVariant *a[4] = { &v[0], &v[1], &v[2], &v[3] };
            _layer->FuncCall(0, TJS_W("update"), nullptr, nullptr, 4, a, _layer);
        }

    private:
        using Row = void (*)(MeshPainter &, tjs_uint32 *dst, tjs_int len, const tjs_uint32 *src, tjs_int sx, tjs_int sy, tjs_int dx, tjs_int dy, tjs_int pitch);

        static tjs_intptr_t address(iTJSDispatch2 *object, const tjs_char *name) {
            tTJSVariant v;
            const tjs_error error = object->PropGet(0, name, nullptr, &v, object);
            if(TJS_FAILED(error)) TJSThrowFrom_tjs_error(error, name);
            return static_cast<tjs_intptr_t>(v.AsInteger());
        }
        static tjs_int times(tjs_int a, tjs_int w) { return static_cast<tjs_int>(static_cast<tjs_int64>(a) * w / 65536); }
        static tjs_int part(tjs_int num, tjs_int den) { return static_cast<tjs_int>(static_cast<tjs_int64>(num) * 65536 / den); }

        // 0x100b8a80: the half of a cell with the corners 0, 1, 2 or 1, 2, 3
        void triangle(const double (&s)[4], const MotionPoint (&cell)[4], bool first) {
            if(s[2] <= s[0] || s[3] <= s[1]) return;
            const tjs_int x0 = static_cast<tjs_int>(s[0] * 65536.0 - 32768.0), y0 = static_cast<tjs_int>(s[1] * 65536.0 - 32768.0);
            const tjs_int x1 = static_cast<tjs_int>(s[2] * 65536.0 - 32768.0), y1 = static_cast<tjs_int>(s[3] * 65536.0 - 32768.0);
            tjs_int cx[4], cy[4], px[3], py[3];
            for(int i = 0; i < 4; ++i) cx[i] = static_cast<tjs_int>(cell[i].x * 65536.0), cy[i] = static_cast<tjs_int>(cell[i].y * 65536.0);
            for(int i = 0; i < 3; ++i) px[i] = cx[i + (first ? 0 : 1)], py[i] = cy[i + (first ? 0 : 1)];
            tTVPRect clip = _clip;
            clip.left = std::max(clip.left, 0), clip.top = std::max(clip.top, 0);
            clip.right = std::min(clip.right, _toWidth), clip.bottom = std::min(clip.bottom, _toHeight);
            if(clip.left >= clip.right || clip.top >= clip.bottom) return;
            const tjs_int minY = std::min({ py[0], py[1], py[2] }), maxY = std::max({ py[0], py[1], py[2] });

            // steps in the source for one pixel to the right
            const tjs_int ax = first ? cx[1] - cx[0] : cx[3] - cx[2], ay = first ? cy[1] - cy[0] : cy[3] - cy[2]; // along x
            const tjs_int bx = first ? cx[2] - cx[0] : cx[3] - cx[1], by = first ? cy[2] - cy[0] : cy[3] - cy[1]; // along y
            const double unit = 1.0 / 65536.0;
            tjs_int stepX = 0, stepY = 0;
            if(ay == 0) {
                stepX = static_cast<tjs_int>((x1 - x0) / (ax * unit));
            } else if(by == 0) {
                stepY = static_cast<tjs_int>((y1 - y0) / (bx * unit));
            } else {
                const double d = (ax * unit) / (ay * unit) - (bx * unit) / (by * unit);
                stepX = static_cast<tjs_int>(((x1 - x0) / (ay * unit)) / d);
                stepY = static_cast<tjs_int>(((y0 - y1) / (by * unit)) / d);
            }

            const tjs_int from = std::max((minY + 32768) / 65536, clip.top), to = std::min((maxY + 32768) / 65536, clip.bottom - 1);
            tjs_int ex[2] = {}, sx[2] = {}, sy[2] = {};
            for(tjs_int line = from; line <= to; ++line) {
                const tjs_int y = line * 65536;
                if(y < minY || y >= maxY) continue;
                // the two edges that this line meets
                int code[2] = { 3, 3 };
                tjs_int where[2] = {};
                bool flat = false;
                for(int i = 0; i < 3; ++i) {
                    const int j = (i + 1) % 3;
                    if(py[i] == y && py[j] == y) {
                        code[0] = code[1] = i;
                        where[0] = px[i] < px[j] ? 0 : 65536;
                        where[1] = 65536 - where[0];
                        flat = true;
                        break;
                    }
                }
                for(int e = 0; e < 2 && !flat; ++e) {
                    for(int i = 0; i < 3; ++i) {
                        const int j = (i + 1) % 3;
                        if(e == 1 && i == code[0]) continue;
                        if(py[i] <= y && y < py[j]) where[e] = part(y - py[i], py[j] - py[i]);
                        else if(y < py[i] && py[j] <= y) where[e] = part(py[i] - y, py[i] - py[j]);
                        else continue;
                        code[e] = i;
                        break;
                    }
                }
                for(int e = 0; e < 2; ++e) {
                    const int i = code[e];
                    if(i > 2) continue;
                    ex[e] = times(px[(i + 1) % 3] - px[i], where[e]) + px[i];
                    if(first) {
                        sx[e] = i == 0 ? times(x1 - x0, where[e]) + x0 : i == 1 ? times(x0 - x1, where[e]) + x1 : x0;
                        sy[e] = i == 0 ? y0 : i == 1 ? times(y1 - y0, where[e]) + y0 : times(y0 - y1, where[e]) + y1;
                    } else {
                        sx[e] = i == 0 ? times(x0 - x1, where[e]) + x1 : i == 1 ? times(x1 - x0, where[e]) + x0 : x1;
                        sy[e] = i == 0 ? times(y1 - y0, where[e]) + y0 : i == 1 ? y1 : times(y0 - y1, where[e]) + y1;
                    }
                }
                const int l = ex[1] < ex[0] ? 1 : 0;
                const auto up = [](tjs_int v) { return static_cast<tjs_int>((static_cast<tjs_uint32>(v) + 0x7FFFFFFFu) >> 16) - 0x7FFF; };
                const tjs_int rest = 0xFFFF - ((ex[l] - 1) & 0xFFFF);
                tjs_int u = sx[l] + times(stepX, rest), v = sy[l] + times(stepY, rest), begin = up(ex[l]);
                const tjs_int end = std::min(up(ex[l ^ 1]), clip.right);
                if(begin < clip.left) {
                    u += (clip.left - begin) * stepX;
                    v += (clip.left - begin) * stepY;
                    begin = clip.left;
                }
                if(end > begin) row(reinterpret_cast<tjs_uint32 *>(_to + static_cast<std::ptrdiff_t>(line) * _toPitch) + begin, end - begin, u, v, stepX, stepY);
            }
        }

        bool inside(tjs_int u, tjs_int v) const {
            return u >> 16 >= _part.left && u >> 16 < _part.right && v >> 16 >= _part.top && v >> 16 < _part.bottom;
        }
        // 0x100ba4c0 and 0x100b9e30
        void row(tjs_uint32 *dst, tjs_int len, tjs_int u, tjs_int v, tjs_int du, tjs_int dv) {
            u += 32768, v += 32768;
            while(len > 0 && !inside((len - 1) * du + u, (len - 1) * dv + v)) --len;
            while(len > 0 && !inside(u, v)) ++dst, --len, u += du, v += dv;
            if(len <= 0) return;
            const bool smooth = _smooth && !_holdAlpha && (_method == 0 || _method == 0xB);
            if(!smooth) {
                // Rows that follow a row of the source are drawn by other functions (0x100b8a80), and with
                // additive alpha by those that mix by alpha
                const auto *line = reinterpret_cast<const tjs_uint32 *>(_from + static_cast<std::ptrdiff_t>(v >> 16) * _fromPitch);
                if(dv == 0 && _method == 0xC)
                    return _opacity == 255 ? TVPStretchAlphaBlend_a(dst, len, line, u, du) : TVPStretchAlphaBlend_ao(dst, len, line, u, du, _opacity);
                if(dv == 0 && _method == 0xB && _opacity != 255 && !_holdAlpha) return TVPStretchAlphaBlend_o(dst, len, line, u, du, _opacity);
                return nearest(dst, len, reinterpret_cast<const tjs_uint32 *>(_from), u, v, du, dv, _fromPitch);
            }
            u -= 32768, v -= 32768;
            const auto pixel = [&](tjs_uint32 *to, tjs_int pu, tjs_int pv) { // false: all four neighbours are there
                const auto at = [&](int x, int y) {
                    x = std::clamp(x, _part.left, _part.right - 1), y = std::clamp(y, _part.top, _part.bottom - 1);
                    return reinterpret_cast<const tjs_uint32 *>(_from + static_cast<std::ptrdiff_t>(y) * _fromPitch)[x];
                };
                const int x = pu >> 16, y = pv >> 16;
                if(x >= _part.left && x + 1 < _part.right && y >= _part.top && y + 1 < _part.bottom) return false;
                tjs_int bx = (pu & 0xFFFF) >> 8, by = (pv & 0xFFFF) >> 8;
                bx += bx >> 7, by += by >> 7;
                const tjs_uint32 c = mix(mix(at(x, y), at(x + 1, y), bx), mix(at(x, y + 1), at(x + 1, y + 1), bx), by);
                nearest(to, 1, &c, 0, 0, 0, 0, 4);
                return true;
            };
            while(len > 0 && pixel(dst + len - 1, (len - 1) * du + u, (len - 1) * dv + v)) --len;
            while(len > 0 && pixel(dst, u, v)) ++dst, --len, u += du, v += dv;
            if(len <= 0) return;
            const auto *src = reinterpret_cast<const tjs_uint32 *>(_from);
            if(_method == 0) {
                if(_opacity == 255) TVPInterpLinTransCopy(dst, len, src, u, v, du, dv, _fromPitch);
                else TVPInterpLinTransConstAlphaBlend(dst, len, src, u, v, du, dv, _fromPitch, _opacity);
            } else if(_opacity == 255) {
                TVPInterpLinTransAdditiveAlphaBlend(dst, len, src, u, v, du, dv, _fromPitch);
            } else {
                TVPInterpLinTransAdditiveAlphaBlend_o(dst, len, src, u, v, du, dv, _fromPitch, _opacity);
            }
        }
        static tjs_uint32 mix(tjs_uint32 a, tjs_uint32 b, tjs_int by) {
            tjs_uint32 a1 = a & 0x00FF00FF, b1 = b & 0x00FF00FF;
            const tjs_uint32 low = (a1 + ((b1 - a1) * by >> 8)) & 0x00FF00FF;
            a = (a >> 8) & 0x00FF00FF, b = (b >> 8) & 0x00FF00FF;
            return low | ((a + ((b - a) * by >> 8)) & 0x00FF00FF) << 8;
        }
        void nearest(tjs_uint32 *dst, tjs_int len, const tjs_uint32 *src, tjs_int u, tjs_int v, tjs_int du, tjs_int dv, tjs_int pitch) const {
            const bool full = _opacity == 255;
            const tjs_int o = _opacity;
            switch(_method) {
                case 0:
                    if(!full) return _holdAlpha ? TVPLinTransConstAlphaBlend_HDA(dst, len, src, u, v, du, dv, pitch, o)
                                                : TVPLinTransConstAlphaBlend(dst, len, src, u, v, du, dv, pitch, o);
                    return _holdAlpha ? TVPLinTransColorCopy(dst, len, src, u, v, du, dv, pitch) : TVPLinTransCopy(dst, len, src, u, v, du, dv, pitch);
                case 1:
                    return full ? TVPLinTransCopyOpaqueImage(dst, len, src, u, v, du, dv, pitch) : TVPLinTransConstAlphaBlend_d(dst, len, src, u, v, du, dv, pitch, o);
                case 2:
                    if(full) return _holdAlpha ? TVPLinTransAlphaBlend_HDA(dst, len, src, u, v, du, dv, pitch) : TVPLinTransAlphaBlend(dst, len, src, u, v, du, dv, pitch);
                    return _holdAlpha ? TVPLinTransAlphaBlend_HDA_o(dst, len, src, u, v, du, dv, pitch, o) : TVPLinTransAlphaBlend_o(dst, len, src, u, v, du, dv, pitch, o);
                case 3:
                    return full ? TVPLinTransAlphaBlend_d(dst, len, src, u, v, du, dv, pitch) : TVPLinTransAlphaBlend_do(dst, len, src, u, v, du, dv, pitch, o);
                case 0xB:
                    if(full) return _holdAlpha ? TVPLinTransAdditiveAlphaBlend_HDA(dst, len, src, u, v, du, dv, pitch) : TVPLinTransAdditiveAlphaBlend(dst, len, src, u, v, du, dv, pitch);
                    return _holdAlpha ? TVPLinTransAdditiveAlphaBlend_HDA_o(dst, len, src, u, v, du, dv, pitch, o) : TVPLinTransAdditiveAlphaBlend_o(dst, len, src, u, v, du, dv, pitch, o);
                case 0xC:
                    return full ? TVPLinTransAdditiveAlphaBlend_a(dst, len, src, u, v, du, dv, pitch) : TVPLinTransAdditiveAlphaBlend_ao(dst, len, src, u, v, du, dv, pitch, o);
                case 0xE:
                    return full ? TVPLinTransAlphaBlend_a(dst, len, src, u, v, du, dv, pitch) : TVPLinTransAlphaBlend_ao(dst, len, src, u, v, du, dv, pitch, o);
                case 0xF:
                    return full ? TVPLinTransCopyOpaqueImage(dst, len, src, u, v, du, dv, pitch) : TVPLinTransConstAlphaBlend_a(dst, len, src, u, v, du, dv, pitch, o);
                default: return;
            }
        }

        iTJSDispatch2 *_layer, *_source;
        const tjs_uint8 *_from = nullptr;
        tjs_uint8 *_to = nullptr;
        int _face = 0, _method = 0, _opacity = 255, _fromWidth = 0, _fromHeight = 0, _fromPitch = 0, _toWidth = 0, _toHeight = 0, _toPitch = 0;
        bool _holdAlpha = false, _smooth = false;
        tTVPRect _clip, _part; // on the layer, and the rectangle asked for in the source
    };

    // The points of a patch in a grid, 0x100a8f20
    inline std::vector<MotionPoint> gridOf(const MotionPatch &patch, int divX, int divY) {
        std::vector<MotionPoint> p;
        for(int j = 0; j <= divY; ++j)
            for(int i = 0; i <= divX; ++i) p.push_back(core::motionBezier(patch, { static_cast<double>(i) / divX, static_cast<double>(j) / divY }));
        return p;
    }

    // debugMeshApp and debugBezierApp of a layer: how the last mesh is shown on top of it
    class LayerMesh {
    public:
        tTJSVariant getMesh() const { return _mesh; }
        void setMesh(tTJSVariant v) { _mesh = v; }
        tTJSVariant getBezier() const { return _bezier; }
        void setBezier(tTJSVariant v) { _bezier = v; }

    private:
        tTJSVariant _mesh, _bezier;
    };

    // (source, left, top, width, height, points, divX, divY, stretch, clear) for a copy,
    // (source, left, top, width, height, points, divX, divY, mode, opacity, stretch) for an operation
    inline tjs_error drawMesh(iTJSDispatch2 *self, tjs_int count, tTJSVariant **p, bool patch, bool copy) {
        if(count < 8) return TJS_E_BADPARAMCOUNT;
        iTJSDispatch2 *source = p[0]->Type() == tvtObject ? p[0]->AsObjectNoAddRef() : nullptr;
        if(!source) return TJS_E_INVALIDPARAM;
        const auto n = [&](int i, int missing) { return count > i && p[i]->Type() != tvtVoid ? static_cast<int>(p[i]->AsInteger()) : missing; };
        const int divX = n(6, 1), divY = n(7, 1);
        if(divX < 1 || divY < 1) return TJS_S_OK;
        const auto points = patch ? gridOf(patchOf(*p[5]), divX, divY) : pointsOf(*p[5]);
        MeshPainter painter(self, source);
        const bool hold = MeshPainter::number(self, TJS_W("holdAlpha")) != 0;
        if(copy) {
            if(painter.face() != 0 && painter.face() != 1 && painter.face() != 4) TVPThrowExceptionMessage(TJS_W("not drawable face type."));
            if(n(9, 0)) {
                tTJSVariant v[5] = { whole(0), whole(0), whole(MeshPainter::number(self, TJS_W("width"))), whole(MeshPainter::number(self, TJS_W("height"))),
                                     whole(MeshPainter::number(self, TJS_W("neutralColor"))) };
                tTJSVariant *a[5] = { &v[0], &v[1], &v[2], &v[3], &v[4] };
                self->FuncCall(0, TJS_W("fillRect"), nullptr, nullptr, 5, a, self);
            }
            painter.draw(n(1, 0), n(2, 0), n(3, 0), n(4, 0), points, divX, divY, 0, 255, painter.face() == 1 && hold, n(8, 0));
        } else {
            int mode = n(8, 0x80);
            if(mode == 0x80) { // 0x100aaa50
                mode = MeshPainter::number(self, TJS_W("type"));
                if(mode < 2 || mode == 6 || mode == 7 || mode > 0x1C) mode = 1;
            }
            const int method = painter.methodOf(mode);
            if(method < 0) TVPThrowExceptionMessage(TJS_W("not drawable face type"));
            painter.draw(n(1, 0), n(2, 0), n(3, 0), n(4, 0), points, divX, divY, method, n(9, 255), hold, n(10, 0));
        }
        const auto look = [&](const tjs_char *property) {
            tTJSVariant v;
            self->PropGet(0, property, nullptr, &v, self);
            return v;
        };
        const tTJSVariant mesh = look(TJS_W("debugMeshApp"));
        if(mesh.Type() != tvtVoid) LineArt(self, mesh, mesh).grid(points, divX, divY);
        if(patch) {
            const tTJSVariant bezier = look(TJS_W("debugBezierApp"));
            if(bezier.Type() != tvtVoid) LineArt(self, bezier, bezier).patch(patchOf(*p[5]), false);
        }
        return TJS_S_OK;
    }

} // namespace motion::script
