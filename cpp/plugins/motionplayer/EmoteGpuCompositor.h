//
// EmoteGpuCompositor.h — GPU drawing primitives for the E-mote renderer.
//
// With the OpenGL render manager a tTVPBaseBitmap is a GPU texture, so every
// GetScanLine()/GetScanLineForWrite() costs a full glReadPixels stall and a
// full re-upload. Everything here therefore stays on the GPU: sprites are
// submitted as triangle lists and masks are applied with blend state.
//
// Offscreen bitmaps handled by this class hold PREMULTIPLIED alpha. That lets
// sprites be blended with fixed-function (ONE, ONE_MINUS_SRC_ALPHA) instead of
// "AlphaBlend_d", which must copy the destination region before every draw, and
// it gives fringe-free bilinear filtering. blendToLayer() converts back to the
// straight alpha used by Kirikiri layers.
//
#pragma once

#include <map>
#include <string>
#include <vector>

#include "visual/LayerBitmapIntf.h"
#include "visual/RenderManager.h"
#include "visual/ogl/ogl_common.h"
#include "core/EmoteEffects.h"
#include "core/EmotePose.h"

namespace motion {

    // dst[i] is the target position of texel position src[i]. Three of them make a triangle: in this
    // order, or if there is an index as it names them.
    struct EmoteTriangles {
        std::vector<tTVPPointD> dst;
        std::vector<tTVPPointD> src;
        std::vector<tjs_uint16> index;
        static constexpr size_t kMaxPoints = 65535;

        void clear() {
            dst.clear();
            src.clear();
            index.clear();
        }
        // without an index
        EmoteTriangles flat() const {
            if(index.empty()) return *this;
            EmoteTriangles to;
            for(const auto i : index) to.add(dst[i], src[i]);
            return to;
        }
        void add(const tTVPPointD &d, const tTVPPointD &s) {
            dst.push_back(d);
            src.push_back(s);
        }
        // Corners in order: left-top, right-top, left-bottom, right-bottom.
        void addQuad(const tTVPPointD d[4], const tTVPPointD s[4]) {
            static constexpr int order[6] = { 0, 1, 2, 1, 2, 3 };
            for(int i : order) add(d[i], s[i]);
        }
        int triangleCount() const { return static_cast<int>((index.empty() ? dst.size() : index.size()) / 3); }
    };

    static_assert(core::kDrawListVersion == 1, "this renderer was written for another draw list");

    class EmoteGpuCompositor {
    public:
        static bool available() {
            static const bool gpu = !TVPIsSoftwareRenderManager();
            return gpu;
        }

        // While one of these lives: pictures cover a pixel wholly from an alpha of 64 on, or not at all
        // (masks, 0x100268b0), or the pixel that lies nearest is shown, without a filter (stNearest).
        class Hard {
        public:
            explicit Hard(bool on) : _before(hard()) { hard() = on; }
            ~Hard() { hard() = _before; }
            Hard(const Hard &) = delete;
            Hard &operator=(const Hard &) = delete;

        private:
            bool _before;
        };
        class Nearest {
        public:
            explicit Nearest(bool on) : _before(nearest()) { nearest() = on; }
            ~Nearest() { nearest() = _before; }
            Nearest(const Nearest &) = delete;
            Nearest &operator=(const Nearest &) = delete;

        private:
            bool _before;
        };

        // Every picture is a layer of its own (SeparateLayerAdaptor, 0x10050d70): such a layer leaves the alpha of
        // what is below it as it is, and shows nothing where nothing is.
        class Layers {
        public:
            explicit Layers(bool on) : _before(layers()) { layers() = on; }
            ~Layers() { layers() = _before; }
            Layers(const Layers &) = delete;
            Layers &operator=(const Layers &) = delete;

        private:
            bool _before;
        };

        // premultiplied src OVER premultiplied dst
        static void drawPremultiplied(tTVPBaseBitmap *dst, const tTVPRect &clip,
                                      const tTVPBaseBitmap *src,
                                      const EmoteTriangles &tris, int opacity) {
            if(hard() || nearest()) {
                static iTVPRenderMethod *variants[4] = {};
                const int which = (hard() ? 1 : 0) + (nearest() ? 2 : 0);
                auto &m = variants[which];
                if(!m) {
                    const std::string script = std::string("uniform float opacity;\nuniform vec2 texels;\nvoid main() {\n") +
                        (nearest() ? "    vec4 s = texture2D(tex0, (floor(v_texCoord0 * texels) + 0.5) / texels) * opacity;\n"
                                   : "    vec4 s = texture2D(tex0, v_texCoord0) * opacity;\n") +
                        (hard() ? "    gl_FragColor = vec4(step(0.2494, s.a));\n}" : "    gl_FragColor = s;\n}");
                    m = compile(("EmoteOver" + std::to_string(which)).c_str(), script.c_str(), 1, 0)
                            ->SetBlendFuncSeparate(kFuncAdd, kOne, kOneMinusSrcAlpha, kOne, kOneMinusSrcAlpha);
                }
                if(nearest()) tellTexels(m, src);
                submit(m, dst, clip, src, tris, opacity);
                return;
            }
            static iTVPRenderMethod *method =
                compile("EmotePremulOver", kScaleShader, 1, 0)
                    ->SetBlendFuncSeparate(kFuncAdd, kOne, kOneMinusSrcAlpha,
                                           kOne, kOneMinusSrcAlpha);
            submit(method, dst, clip, src, tris, opacity);
        }

        // The same times the alpha of a shape, which lies as dst does.
        static void drawMasked(tTVPBaseBitmap *dst, const tTVPRect &clip, const tTVPBaseBitmap *src, const EmoteTriangles &tris,
                               int opacity, const tTVPBaseBitmap *shape) {
            static iTVPRenderMethod *variants[2] = {};
            auto &m = variants[nearest()];
            if(!m) {
                const std::string script = std::string("uniform float opacity;\nuniform vec2 texels;\nvoid main() {\n"
                    "    vec4 s = texture2D(tex0, ") + (nearest() ? "(floor(v_texCoord0 * texels) + 0.5) / texels" : "v_texCoord0") + ");\n"
                    "    gl_FragColor = s * opacity * texture2D(tex1, v_texCoord1).a;\n}";
                m = compile(nearest() ? "EmoteMaskedNear" : "EmoteMasked", script.c_str(), 2, 0)
                        ->SetBlendFuncSeparate(kFuncAdd, kOne, kOneMinusSrcAlpha, kOne, kOneMinusSrcAlpha);
            }
            if(nearest()) tellTexels(m, src);
            submit(m, dst, clip, src, tris, opacity, nullptr, shape);
        }

        // content *= mask.a, or 1 - mask.a   (both bitmaps share the same origin)
        static void multiplyByAlpha(tTVPBaseBitmap *content, const tTVPRect &rect,
                                    const tTVPBaseBitmap *mask, bool outside = false) {
            static iTVPRenderMethod *inside =
                compile("EmoteMaskAlpha", kScaleShader, 1, 0)
                    ->SetBlendFuncSeparate(kFuncAdd, kZero, kSrcAlpha, kZero, kSrcAlpha);
            static iTVPRenderMethod *around =
                compile("EmoteMaskOutside", kScaleShader, 1, 0)
                    ->SetBlendFuncSeparate(kFuncAdd, kZero, kOneMinusSrcAlpha, kZero, kOneMinusSrcAlpha);
            submit(outside ? around : inside, content, rect, mask, rectTriangles(rect, 0, 0), 255);
        }

        // dst.a = shape.a * scale + offset, or with 1 - shape.a: a shape that fades (0x100268b0). Both have the same origin.
        static void ramp(tTVPBaseBitmap *dst, const tTVPRect &rect, const tTVPBaseBitmap *shape, float scale, float offset, bool reversed) {
            static iTVPRenderMethod *method =
                compile("EmoteRamp",
                        "uniform vec4 line;\n"
                        "void main() {\n"
                        "    float a = texture2D(tex0, v_texCoord0).a;\n"
                        "    a = clamp((a * line.x + line.y) * line.z + line.w, 0.0, 1.0);\n"
                        "    gl_FragColor = vec4(floor(a * 255.0 + 0.001) / 255.0);\n"
                        "}", 1, 0)->SetBlendFuncSeparate(kFuncAdd, kOne, kZero, kOne, kZero);
            float line[4] = { reversed ? -1.0f : 1.0f, reversed ? 1.0f : 0.0f, scale, offset };
            method->SetParameterFloatArray(method->EnumParameterID("line"), line, 4);
            submit(method, dst, rect, shape, rectTriangles(rect, 0, 0), 255);
        }

        // Unscaled premultiplied copy of rect to (x, y) in dst.
        static void copyOver(tTVPBaseBitmap *dst, const tTVPRect &clip, int x, int y,
                             const tTVPBaseBitmap *src, const tTVPRect &rect) {
            drawPremultiplied(dst, clip, src, rectTriangles(rect, x - rect.left, y - rect.top), 255);
        }

        // premultiplied src OVER a straight-alpha Kirikiri layer image. opaque: the alpha of the layer says nothing (ltOpaque and
        // its like), and the original does not weigh the colours below by it. The GPU can do that without reading the layer.
        static void blendToLayer(iTVPBaseBitmap *layer, const tTVPRect &clip,
                                 const tTVPBaseBitmap *src,
                                 const EmoteTriangles &tris, int opacity, tjs_uint32 tint = 0xFF808080, bool opaque = false) {
            if(opaque) {
                static iTVPRenderMethod *plain =
                    compile("EmotePremulToOpaque",
                            "uniform float opacity;\n"
                            "uniform vec4 tint;\n"
                            "void main() {\n"
                            "    vec4 s = texture2D(tex0, v_texCoord0) * opacity;\n"
                            "    gl_FragColor = vec4(min(s.rgb * tint.bgr * 1.9921875, s.aaa), s.a) * tint.a;\n"
                            "}", 1, 0)->SetBlendFuncSeparate(kFuncAdd, kOne, kOneMinusSrcAlpha, kOne, kOneMinusSrcAlpha);
                plain->SetParameterColor4B(plain->EnumParameterID("tint"), tint);
                submit(plain, layer, clip, src, tris, opacity);
                return;
            }
            static iTVPRenderMethod *method =
                compile("EmotePremulToLayer",
                        "uniform float opacity;\n"
                        "uniform vec4 tint;\n"
                        "void main() {\n"
                        "    vec4 s = texture2D(tex0, v_texCoord0) * opacity;\n"
                        "    s = vec4(min(s.rgb * tint.bgr * 1.9921875, s.aaa), s.a) * tint.a;\n"
                        "    vec4 d = texture2D(tex1, v_texCoord1);\n"
                        "    float da = d.a * (1.0 - s.a);\n"
                        "    float a = s.a + da;\n"
                        "    gl_FragColor = vec4(a > 0.0 ? (s.rgb + d.rgb * da) / a : d.rgb, a);\n" // what nothing covers keeps its colour
                        "}",
                        2, RENDER_METHOD_FLAG_TARGET_AS_INPUT);
            // The same for d.a == 0. Scripts clear the layer before they draw a
            // character, and then the GPU needs no copy of the layer to read from.
            static iTVPRenderMethod *onCleared =
                compile("EmotePremulToClearedLayer",
                        "uniform float opacity;\n"
                        "uniform vec4 tint;\n"
                        "void main() {\n"
                        "    vec4 s = texture2D(tex0, v_texCoord0) * opacity;\n"
                        "    s = vec4(min(s.rgb * tint.bgr * 1.9921875, s.aaa), s.a) * tint.a;\n"
                        "    gl_FragColor = vec4(s.rgb / max(s.a, 0.001), s.a);\n"
                        "}",
                        1, 0);
            // 0x80 in a channel changes nothing. The parameter has blue first, the bitmaps red.
            for(auto *m : { method, onCleared }) m->SetParameterColor4B(m->EnumParameterID("tint"), tint);
            submit(method, layer, clip, src, tris, opacity, onCleared);
        }

        // While one of these lives, the bitmap that effects change holds STRAIGHT alpha: the pixels of a layer as they are. The original
        // changes those. Multiplied by an alpha of 0 to 7 and divided again, 8 bits would lose their colours, which an opaque layer shows.
        class Straight {
        public:
            // opaque: the target is a layer whose alpha says nothing. The original mixes there with the functions of Kirikiri, see formula().
            explicit Straight(bool on, bool opaque = false) : _before(straight()), _opaque(overOpaque()) { straight() = on, overOpaque() = on && opaque; }
            ~Straight() { straight() = _before, overOpaque() = _opaque; }
            Straight(const Straight &) = delete;
            Straight &operator=(const Straight &) = delete;

        private:
            bool _before, _opaque;
        };
        static bool &overOpaque() {
            static bool on = false;
            return on;
        }

        static bool isStraight() { return straight(); }

        // Changes the colours of dst below the triangles by src, a premultiplied picture, and the alpha
        // of dst as core::emoteBlendAlpha(). The original does not weigh the colours by the alpha below.
        static void blendColours(tTVPBaseBitmap *dst, const tTVPRect &clip, const tTVPBaseBitmap *src,
                                 const EmoteTriangles &tris, int opacity, int mode) {
            if(blendsAlone(mode)) return blendWithoutReading(dst, clip, src, tris, opacity, mode);
            static std::map<int, iTVPRenderMethod *> methods;
            auto &method = methods[mode * 16 + 8 * overOpaque() + 4 * straight() + 2 * layers() + nearest()];
            if(!method) {
                const std::string name = std::string(layers() ? "EmoteLayer" : "EmoteBlend") + (nearest() ? "Near" : "") + (straight() ? "Straight" : "") + (overOpaque() ? "Opaque" : "") + std::to_string(mode);
                const bool grey = layers() && mode == core::kBlendGray; // a picture of what is below in grey, laid over it
                const bool scaled = mode == core::kBlendAdd || mode == core::kBlendBurn5;
                const std::string script = std::string("uniform float opacity;\nuniform vec2 texels;\n"
                    "vec3 change(vec3 d, vec3 s, float a) { ") + formula(mode) + " }\n"
                    "void main() {\n"
                    "    vec4 own = texture2D(tex0, " + (nearest() ? "(floor(v_texCoord0 * texels) + 0.5) / texels" : "v_texCoord0") + "), s = own * opacity;\n"
                    "    vec4 d = texture2D(tex1, v_texCoord1);\n"
                    "    vec3 below = " + (straight() ? "d.rgb" : "d.rgb / max(d.a, 0.001)") + ";\n"
                    "    vec3 c = clamp(change(below, s.rgb / max(s.a, 0.001), s.a), 0.0, 1.0);\n" +
                    "    float a = " + (grey ? "s.a + d.a * (1.0 - s.a)" : layers() ? "d.a" : std::string("mix(d.a, ") + formulaOfAlpha(mode) + ", s.a)") + ";\n" +
                    (straight() ? (grey ? "    gl_FragColor = vec4((c * s.a + d.rgb * d.a * (1.0 - s.a)) / max(a, 0.001), a);\n" :
                                   scaled ? "    gl_FragColor = vec4(c, a);\n" : "    gl_FragColor = vec4(mix(below, c, s.a), a);\n") :
                     grey ? "    gl_FragColor = vec4(c * s.a + d.rgb * (1.0 - s.a), a);\n" : scaled ? "    gl_FragColor = vec4(c * a, a);\n" : "    gl_FragColor = vec4(mix(below, c, s.a) * a, a);\n") +
                    "}";
                method = compile(name.c_str(), script.c_str(), 2, RENDER_METHOD_FLAG_TARGET_AS_INPUT);
            }
            if(nearest()) tellTexels(method, src);
            submit(method, dst, clip, src, tris, mode == core::kBlendGray && !layers() ? 255 : opacity);
        }

        // Modes that the GPU can mix by itself. The shader need not know what lies below, so nothing has to be
        // copied before (two render passes less for each picture), and pictures can share a draw call.
        static bool blendsAlone(int mode) {
            return mode == core::kBlendAdd || mode == core::kBlendMultiply || mode == core::kBlendScreen || mode == core::kBlendBurn5;
        }
        // With D = d * A below and S = s * a above, both premultiplied, the alpha A below staying as it is:
        // multiply d (1 - a + s a) = D (1 - a + S), add D + S A, screen D (1 - S) + S A, burn D - (a - S) A.
        // Below as straight colours A is left out.
        static void blendWithoutReading(tTVPBaseBitmap *dst, const tTVPRect &clip, const tTVPBaseBitmap *src,
                                        const EmoteTriangles &tris, int opacity, int mode) {
            static std::map<int, iTVPRenderMethod *> methods;
            auto &method = methods[mode * 4 + 2 * straight() + nearest()];
            if(!method) {
                const std::string script = std::string("uniform float opacity;\nuniform vec2 texels;\nvoid main() {\n"
                    "    vec4 s = texture2D(tex0, ") + (nearest() ? "(floor(v_texCoord0 * texels) + 0.5) / texels" : "v_texCoord0") + ") * opacity;\n"
                    "    gl_FragColor = " + (mode == core::kBlendMultiply ? "vec4(1.0 - s.a + s.rgb, s.a)" : mode == core::kBlendBurn5 ? "vec4(s.a - s.rgb, s.a)" : "s") + ";\n}";
                method = compile((std::string(nearest() ? "EmoteMixNear" : "EmoteMix") + (straight() ? "Straight" : "") + std::to_string(mode)).c_str(), script.c_str(), 1, 0)
                             ->SetBlendFuncSeparate(mode == core::kBlendBurn5 ? kFuncReverseSubtract : kFuncAdd,
                                                    mode == core::kBlendMultiply ? kZero : straight() ? kOne : kDstAlpha,
                                                    mode == core::kBlendMultiply ? kSrcColor : mode == core::kBlendScreen ? kOneMinusSrcColor : kOne,
                                                    kZero, kOne);
            }
            if(nearest()) tellTexels(method, src);
            submit(method, dst, clip, src, tris, opacity);
        }

        // Shows other where the triangles of shape are opaque. other lies as dst does.
        static void replaceBelow(tTVPBaseBitmap *dst, const tTVPRect &clip, const tTVPBaseBitmap *shape,
                                 const EmoteTriangles &tris, const tTVPBaseBitmap *other) {
            static iTVPRenderMethod *weighed =
                compile("EmoteReplaceBelow",
                        "void main() {\n"
                        "    float a = texture2D(tex0, v_texCoord0).a;\n"
                        "    vec4 o = texture2D(tex1, v_texCoord1), d = texture2D(tex2, v_texCoord2);\n"
                        "    float both = mix(d.a, o.a, a);\n"
                        "    gl_FragColor = vec4(mix(d.rgb / max(d.a, 0.001), o.rgb / max(o.a, 0.001), a) * both, both);\n"
                        "}",
                        3, RENDER_METHOD_FLAG_TARGET_AS_INPUT);
            static iTVPRenderMethod *plain =
                compile("EmoteReplaceStraight",
                        "void main() {\n"
                        "    float a = texture2D(tex0, v_texCoord0).a;\n"
                        "    gl_FragColor = mix(texture2D(tex2, v_texCoord2), texture2D(tex1, v_texCoord1), a);\n"
                        "}",
                        3, RENDER_METHOD_FLAG_TARGET_AS_INPUT);
            submit(straight() ? plain : weighed, dst, clip, shape, tris, 255, nullptr, other);
        }

        // dst as it was before (all three lie alike), but for what the shape lets through:
        // its inside, or all around it. An effect below a mask needs what it lies on.
        static void keepWithin(tTVPBaseBitmap *dst, const tTVPRect &rect, const tTVPBaseBitmap *shape,
                               const tTVPBaseBitmap *before, bool outside) {
            // Straight colours count by their alpha, too, and where there is none as they are.
            const auto make = [](const char *name, const char *first, const char *second, bool weigh) {
                const std::string script = std::string("uniform float opacity;\n"
                    "void main() {\n"
                    "    float a = texture2D(tex0, v_texCoord0).a * opacity;\n"
                    "    vec4 p = texture2D(") + first + "), q = texture2D(" + second + ");\n" +
                    (weigh ? "    float both = mix(p.a, q.a, a), part = both > 0.0 ? q.a * a / both : a;\n"
                             "    gl_FragColor = vec4(mix(p.rgb, q.rgb, part), both);\n"
                           : "    gl_FragColor = mix(p, q, a);\n") +
                    "}";
                return compile(name, script.c_str(), 3, RENDER_METHOD_FLAG_TARGET_AS_INPUT);
            };
            static iTVPRenderMethod *inside[2] = { make("EmoteKeepInside", "tex1, v_texCoord1", "tex2, v_texCoord2", false),
                                                   make("EmoteKeepInsideStraight", "tex1, v_texCoord1", "tex2, v_texCoord2", true) };
            static iTVPRenderMethod *around[2] = { make("EmoteKeepAround", "tex2, v_texCoord2", "tex1, v_texCoord1", false),
                                                   make("EmoteKeepAroundStraight", "tex2, v_texCoord2", "tex1, v_texCoord1", true) };
            submit((outside ? around : inside)[straight()], dst, rect, shape, rectTriangles(rect, 0, 0), 255, nullptr, before);
        }
        static void copyRect(tTVPBaseBitmap *dst, const tTVPRect &rect, const tTVPBaseBitmap *src) {
            copyTriangles(dst, rect, src, rectTriangles(rect, 0, 0));
        }
        // From straight alpha.
        static iTVPRenderMethod *premultiply() {
            static iTVPRenderMethod *method =
                compile("EmoteFromLayer",
                        "void main() {\n"
                        "    vec4 s = texture2D(tex0, v_texCoord0);\n"
                        "    gl_FragColor = vec4(s.rgb * s.a, s.a);\n"
                        "}", 1, 0)->SetBlendFuncSeparate(kFuncAdd, kOne, kZero, kOne, kZero);
            return method;
        }
        // The same rectangle of another bitmap, pixel by pixel.
        static void copyPixels(iTVPBaseBitmap *dst, const tTVPRect &rect, const iTVPBaseBitmap *src) {
            submit(copying(), dst, rect, src, rectTriangles(rect, 0, 0), 255);
        }
        // Straight pixels as the original weighs them for a blur (tTVPARGB_AA): whole numbers, rounded down.
        static void weighForBlur(tTVPBaseBitmap *dst, const tTVPRect &rect, const tTVPBaseBitmap *src) {
            static iTVPRenderMethod *method =
                compile("EmoteWeighForBlur",
                        "void main() {\n"
                        "    vec4 s = floor(texture2D(tex0, v_texCoord0) * 255.0 + 0.5);\n"
                        "    gl_FragColor = vec4(floor(s.rgb * (s.a + step(127.5, s.a)) / 256.0 + 0.0005), s.a) / 255.0;\n"
                        "}", 1, 0)->SetBlendFuncSeparate(kFuncAdd, kOne, kZero, kOne, kZero);
            submit(method, dst, rect, src, rectTriangles(rect, 0, 0), 255);
        }
        // Blocks of ASTC (4 x 4) into a bitmap: the pixels from (left, top) on to "to". The card unpacks each pixel by itself, in the middle of
        // it, so no filter sees the blocks; beyond the picture its outermost pixels come again. premultiplied: or straight, for a layer.
        // False when this card cannot do it. Phones and the iPhone have it, desktops mostly not.
        static bool fromAstc(iTVPBaseBitmap *dst, const tTVPRect &to, const uint8_t *blocks, int width, int height, int left, int top, bool premultiplied) {
            static const bool can = available() && TVPCheckGLExtension("GL_KHR_texture_compression_astc_ldr");
            if(!can) return false;
            iTVPTexture2D *packed = TVPGetRenderManager()->CreateTexture2D(blocks, 4, width, height, TVPTextureFormat::e(TVPTextureFormat::Compressed + 0x93B0), 0);
            if(!packed) return false;
            tTVPBaseBitmap from(1, 1, 32);
            from.AssignTexture(packed);
            packed->Release();
            static iTVPRenderMethod *straight =
                compile("EmoteUnpack", kScaleShader, 1, 0)->SetBlendFuncSeparate(kFuncAdd, kOne, kZero, kOne, kZero);
            const double l = left, t = top, r = left + to.get_width(), b = top + to.get_height();
            const tTVPPointD s[4] = { { l, t }, { r, t }, { l, b }, { r, b } };
            const tTVPPointD d[4] = { { double(to.left), double(to.top) }, { double(to.right), double(to.top) }, { double(to.left), double(to.bottom) }, { double(to.right), double(to.bottom) } };
            EmoteTriangles tris;
            tris.addQuad(d, s);
            submit(premultiplied ? premultiply() : straight, dst, to, &from, tris, 255);
            return true;
        }
        static void overLayer(iTVPBaseBitmap *layer, const tTVPRect &rect, const tTVPBaseBitmap *src, tjs_uint32 tint, bool opaque) {
            blendToLayer(layer, rect, src, rectTriangles(rect, 0, 0), 255, tint, opaque);
        }

        // A premultiplied picture without blending: cells and samples for effects.
        static void copyTriangles(tTVPBaseBitmap *dst, const tTVPRect &clip, const tTVPBaseBitmap *src,
                                  const EmoteTriangles &tris) {
            submit(copying(), dst, clip, src, tris, 255);
        }

        // A picture of an atlas in the colours of its corners, 0x10025950, premultiplied as before.
        // corners: 2 x 2 pixels; between them the filter of the textures mixes. neutral: the value
        // of a channel that changes nothing.
        static void colourPicture(tTVPBaseBitmap *dst, int width, int height, const tTVPBaseBitmap *atlas, int left, int top,
                                  const tTVPBaseBitmap *corners, unsigned neutral) {
            static iTVPRenderMethod *method =
                compile("EmoteColourPicture",
                        "uniform float opacity;\n"
                        "void main() {\n"
                        "    vec4 s = texture2D(tex0, v_texCoord0);\n"
                        "    vec4 c = texture2D(tex1, v_texCoord1);\n"
                        "    gl_FragColor = vec4(min(s.rgb * c.rgb * opacity, s.aaa), s.a) * c.a;\n"
                        "}", 2, 0)->SetBlendFuncSeparate(kFuncAdd, kOne, kZero, kOne, kZero);
            // one more pixel on each side, for the filter at the edges
            const tTVPRect rect(0, 0, width + 2, height + 2);
            const EmoteTriangles quad = rectTriangles(rect, 0, 0);
            std::vector<tTVPPointD> from = quad.src, mix = quad.src;
            const double stepX = width > 1 ? 1.0 / (width - 1) : 0.0, stepY = height > 1 ? 1.0 / (height - 1) : 0.0;
            for(size_t i = 0; i < from.size(); ++i) {
                mix[i] = tTVPPointD{ (from[i].x - 1.5) * stepX + 0.5, (from[i].y - 1.5) * stepY + 0.5 };
                from[i].x += left - 1;
                from[i].y += top - 1;
            }
            iTVPTexture2D *target = dst->GetTextureForRender(true, &rect);
            method->SetParameterFloat(method->EnumParameterID("opacity"), 255.0f / static_cast<float>(neutral));
            const tRenderTexQuadArray::Element both[] = { tRenderTexQuadArray::Element(atlas->GetTexture(), from.data()),
                                                          tRenderTexQuadArray::Element(corners->GetTexture(), mix.data()) };
            TVPGetRenderManager()->OperateTriangles(method, quad.triangleCount(), target, nullptr, rect, quad.dst.data(), tRenderTexQuadArray(both));
        }

        // area in cells of cw x ch, counted from the corner of src, of which the first width x height pixels count.
        // Each cell has the colour in its middle. One rectangle, however many cells: they took up to a megabyte of
        // vertices for a picture. A pixel that lies on the edge of a cell belongs to the one that begins there.
        static void cells(tTVPBaseBitmap *dst, const tTVPRect &area, const tTVPBaseBitmap *src, double cw, double ch, int width, int height, double leanX = 0.0, double leanY = 0.0) {
            static iTVPRenderMethod *method =
                compile("EmoteCells",
                        "uniform vec2 texels;\n"
                        "uniform vec4 cell;\n" // its size, that of the picture
                        "uniform vec2 lean;\n" // emotePixelateLean()
                        "void main() {\n"
                        "    vec2 middle = (floor(v_texCoord0 * texels / cell.xy + 0.0005) + 0.5) * cell.xy - lean;\n"
                        "    middle = floor(clamp(middle, vec2(0.0), cell.zw - 1.0) + 0.001) + 0.5;\n"
                        "    gl_FragColor = texture2D(tex0, middle / texels);\n"
                        "}", 1, 0)->SetBlendFuncSeparate(kFuncAdd, kOne, kZero, kOne, kZero);
            tellTexels(method, src);
            float cell[4] = { static_cast<float>(cw), static_cast<float>(ch), static_cast<float>(width), static_cast<float>(height) };
            method->SetParameterFloatArray(method->EnumParameterID("cell"), cell, 4);
            float lean[2] = { static_cast<float>(leanX), static_cast<float>(leanY) };
            method->SetParameterFloatArray(method->EnumParameterID("lean"), lean, 2);
            submit(method, dst, area, src, rectTriangles(area, 0, 0), 255);
        }

        // The mean of the pixels of src up to radius away along the rows, or along the columns. What lies
        // outside of the first size pixels does not count, as in tTVPBaseBitmap::DoBoxBlur. Two pixels
        // are read at once, from the middle between them. One loop for all sizes: a radius that changes with every
        // frame must not compile a shader each time.
        // as: the last step of a blur of straight pixels divides by the alpha as the original does, in whole numbers for less than 256 pixels
        // (TVPDoBoxBlurAvg16_d), else with a half on both sides (its TVPDoBoxBlurAvg32_d).
        enum Straightened { kWeighed, kOfFew, kOfMany };
        static void average(tTVPBaseBitmap *dst, const tTVPRect &area, const tTVPBaseBitmap *src, bool rows, int radius, int size,
                            Straightened as = kWeighed) {
            static iTVPRenderMethod *methods[2][3] = {};
            const int wide = radius > 254; // a loop needs a fixed end
            auto &method = methods[wide][as];
            if(!method) {
                const std::string script = std::string(
                    "uniform vec2 texels;\n"
                    "uniform vec4 reach;\n" // along x, along y, radius, size
                    "void main() {\n"
                    "    vec2 at = v_texCoord0 * texels, along = reach.xy, across = at * (1.0 - along);\n"
                    "    float p = floor(dot(at, along)), first = max(p - reach.z, 0.0), last = min(p + reach.z, reach.w - 1.0);\n"
                    "    vec4 sum = vec4(0.0);\n"
                    "    for(int i = 0; i < ") + (wide ? "4096" : "256") + "; i++) {\n"
                    "        float q = first + 2.0 * float(i);\n"
                    "        if(q > last) break;\n"
                    "        float two = step(q + 0.5, last);\n"
                    "        sum += texture2D(tex0, (across + along * (q + 0.5 + 0.5 * two)) / texels) * (1.0 + two);\n"
                    "    }\n"
                    "    sum /= last - first + 1.0;\n" +
                    (as == kWeighed ? "    gl_FragColor = sum;\n"
                     : as == kOfFew ? "    sum = floor(sum * 255.0 + 0.5);\n"
                                      "    vec3 c = sum.a > 0.5 ? min(floor(sum.rgb * 255.0 / max(sum.a, 1.0) + 0.0005), 255.0) : vec3(0.0);\n"
                                      "    gl_FragColor = vec4(c, sum.a) / 255.0;\n"
                                    : "    sum *= 255.0;\n"
                                      "    vec3 c = min(floor((sum.rgb + 0.5) / (sum.a + 0.5) * 255.0 + 0.002), 255.0);\n"
                                      "    gl_FragColor = vec4(c, sum.a) / 255.0;\n") +
                    "}";
                method = compile(((wide ? "EmoteAverageWide" : "EmoteAverage") + std::to_string(as)).c_str(), script.c_str(), 1, 0)->SetBlendFuncSeparate(kFuncAdd, kOne, kZero, kOne, kZero);
            }
            tellTexels(method, src);
            float reach[4] = { rows ? 1.0f : 0.0f, rows ? 0.0f : 1.0f, static_cast<float>(radius), static_cast<float>(size) };
            method->SetParameterFloatArray(method->EnumParameterID("reach"), reach, 4);
            submit(method, dst, area, src, rectTriangles(area, 0, 0), 255);
        }

    private:
        static bool &hard() {
            static bool on = false;
            return on;
        }
        static bool &nearest() {
            static bool on = false;
            return on;
        }
        static bool &layers() {
            static bool on = false;
            return on;
        }
        static bool &straight() {
            static bool on = false;
            return on;
        }
        static iTVPRenderMethod *copying() {
            static iTVPRenderMethod *method =
                compile("EmoteCopy", kScaleShader, 1, 0)->SetBlendFuncSeparate(kFuncAdd, kOne, kZero, kOne, kZero);
            return method;
        }
        static void tellTexels(iTVPRenderMethod *method, const iTVPBaseBitmap *src) {
            iTVPTexture2D *t = src->GetTexture();
            float size[2] = { static_cast<float>(t->GetInternalWidth()), static_cast<float>(t->GetInternalHeight()) };
            method->SetParameterFloatArray(method->EnumParameterID("texels"), size, 2);
        }
        static const char *formulaOfAlpha(int mode) {
            switch(mode) {
                case core::kBlendLinearDodge: return "min(1.0, d.a + own.a)";
                case core::kBlendLighten: return "max(d.a, own.a)";
                case core::kBlendBurn:
                case core::kBlendLinearBurn: return "max(0.0, d.a + own.a - 1.0)";
                case core::kBlendGray: return "d.a * own.a";
                default: return "d.a";
            }
        }
        static const char *formula(int mode) {
            using namespace core;
            switch(mode) {
                case kBlendAdd: return "return d + s * a;";
                case kBlendLinearDodge: return "return d + s;";
                case kBlendBurn: return "return d - s;";
                case kBlendBurn5: return "return d - (1.0 - s) * a;";
                case kBlendLinearBurn: return "return d + s - 1.0;";
                case kBlendMultiply: return "return d * s;";
                case kBlendScreen: return "return d + s - d * s;";
                case kBlendOverlay:
                    return "return mix(2.0 * d * s, 1.0 - 2.0 * (1.0 - d) * (1.0 - s), step(0.5, d));";
                case kBlendHardLight:
                    return "return mix(2.0 * d * s, 1.0 - 2.0 * (1.0 - d) * (1.0 - s), step(0.5, s));";
                case kBlendSoftLight:
                    return "return pow(max(d, 0.0001), mix(2.0 * (1.0 - s), 0.5 / max(s, 0.001), step(0.5, s)));";
                case kBlendColorDodge: // with whole white above, black below turns white, too
                    return overOpaque() ? "return max(d / max(1.0 - s, 0.0001), step(0.999, s));" : "return d / max(1.0 - s, 0.0001);";
                case kBlendColorBurn: return "return 1.0 - (1.0 - d) / max(s, 0.0001);";
                case kBlendLighten: return "return max(d, s);";
                case kBlendDarken: return "return min(d, s);";
                case kBlendDifference: return "return abs(d - s);";
                case kBlendExclusion: return "return d + s - 2.0 * d * s;";
                // bitmaps hold red in the first channel
                case kBlendGray: // over an opaque layer the weights of doGrayScale()
                    if(overOpaque()) return "return vec3(dot(d, vec3(54.0, 183.0, 19.0) / 256.0)) * s;";
                    return "return dot(d, vec3(0.298912, 0.586611, 0.114478)) * s;";
                default: return "return s;";
            }
        }

        // OpenGL blend enums, spelled out so plugins need no GL headers.
        enum : int {
            kZero = 0,
            kOne = 1,
            kSrcColor = 0x0300,
            kOneMinusSrcColor = 0x0301,
            kDstAlpha = 0x0304,
            kSrcAlpha = 0x0302,
            kOneMinusSrcAlpha = 0x0303,
            kFuncAdd = 0x8006,
            kFuncReverseSubtract = 0x800B
        };

        static constexpr const char *kScaleShader =
            "uniform float opacity;\n"
            "void main() {\n"
            "    gl_FragColor = texture2D(tex0, v_texCoord0) * opacity;\n"
            "}";

        static iTVPRenderMethod *compile(const char *name, const char *script,
                                         int nTex, unsigned int flags) {
            return TVPGetRenderManager()->GetOrCompileRenderMethod(
                name, nullptr, script, nTex, flags);
        }

        static EmoteTriangles rectTriangles(const tTVPRect &rc, int offX, int offY) {
            const double l = rc.left, t = rc.top, r = rc.right, b = rc.bottom;
            const tTVPPointD s[4] = { { l, t }, { r, t }, { l, b }, { r, b } };
            const tTVPPointD d[4] = { { l + offX, t + offY }, { r + offX, t + offY },
                                      { l + offX, b + offY }, { r + offX, b + offY } };
            EmoteTriangles tris;
            tris.addQuad(d, s);
            return tris;
        }

        static void submit(iTVPRenderMethod *method, iTVPBaseBitmap *dst, tTVPRect clip,
                           const iTVPBaseBitmap *src, const EmoteTriangles &tris, int opacity,
                           iTVPRenderMethod *onCleared = nullptr, const tTVPBaseBitmap *second = nullptr) {
            const tTVPRect bounds(0, 0, static_cast<tjs_int>(dst->GetWidth()),
                                  static_cast<tjs_int>(dst->GetHeight()));
            if(tris.triangleCount() == 0 || !TVPIntersectRect(&clip, clip, bounds)) return;

            // The destination keeps its pixels outside the triangles, so it must
            // never be recreated without copying: always ask for a blend target.
            iTVPTexture2D *target = dst->GetTextureForRender(true, &clip);
            if(onCleared && target->IsClearedTransparent()) method = onCleared;
            method->SetParameterOpa(method->EnumParameterID("opacity"), opacity);
            if(second) {
                const tRenderTexQuadArray::Element both[] = {
                    tRenderTexQuadArray::Element(src->GetTexture(), tris.src.data()),
                    tRenderTexQuadArray::Element(second->GetTexture(), tris.dst.data())
                };
                operate(method, tris, target, clip, tRenderTexQuadArray(both));
                return;
            }
            const tRenderTexQuadArray::Element srcTex[] = {
                tRenderTexQuadArray::Element(src->GetTexture(), tris.src.data())
            };
            operate(method, tris, target, clip, tRenderTexQuadArray(srcTex));
        }
        static void operate(iTVPRenderMethod *method, const EmoteTriangles &tris, iTVPTexture2D *target, const tTVPRect &clip,
                            const tRenderTexQuadArray &textures) {
            if(tris.index.empty())
                TVPGetRenderManager()->OperateTriangles(method, tris.triangleCount(), target, nullptr, clip, tris.dst.data(), textures);
            else
                TVPGetRenderManager()->OperateIndexedTriangles(method, static_cast<int>(tris.dst.size()), tris.index.data(),
                                                               static_cast<int>(tris.index.size()), target, nullptr, clip, tris.dst.data(), textures);
        }
    };

} // namespace motion
