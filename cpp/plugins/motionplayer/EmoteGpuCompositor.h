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
#include "core/EmoteEffects.h"

namespace motion {

    // Triangle list: dst[i] is the target position of texel position src[i].
    struct EmoteTriangles {
        std::vector<tTVPPointD> dst;
        std::vector<tTVPPointD> src;

        void clear() {
            dst.clear();
            src.clear();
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
        int triangleCount() const { return static_cast<int>(dst.size() / 3); }
    };

    class EmoteGpuCompositor {
    public:
        static bool available() {
            static const bool gpu = !TVPIsSoftwareRenderManager();
            return gpu;
        }

        // premultiplied src OVER premultiplied dst
        static void drawPremultiplied(tTVPBaseBitmap *dst, const tTVPRect &clip,
                                      const tTVPBaseBitmap *src,
                                      const EmoteTriangles &tris, int opacity) {
            static iTVPRenderMethod *method =
                compile("EmotePremulOver", kScaleShader, 1, 0)
                    ->SetBlendFuncSeparate(kFuncAdd, kOne, kOneMinusSrcAlpha,
                                           kOne, kOneMinusSrcAlpha);
            submit(method, dst, clip, src, tris, opacity);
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

        // Unscaled premultiplied copy of rect to (x, y) in dst.
        static void copyOver(tTVPBaseBitmap *dst, const tTVPRect &clip, int x, int y,
                             const tTVPBaseBitmap *src, const tTVPRect &rect) {
            drawPremultiplied(dst, clip, src, rectTriangles(rect, x - rect.left, y - rect.top), 255);
        }

        // premultiplied src OVER a straight-alpha Kirikiri layer image
        static void blendToLayer(iTVPBaseBitmap *layer, const tTVPRect &clip,
                                 const tTVPBaseBitmap *src,
                                 const EmoteTriangles &tris, int opacity, tjs_uint32 tint = 0xFF808080) {
            static iTVPRenderMethod *method =
                compile("EmotePremulToLayer",
                        "uniform float opacity;\n"
                        "uniform vec4 tint;\n"
                        "void main() {\n"
                        "    vec4 s = texture2D(tex0, v_texCoord0) * opacity;\n"
                        "    s = vec4(min(s.rgb * tint.rgb * 1.9921875, s.aaa), s.a) * tint.a;\n"
                        "    vec4 d = texture2D(tex1, v_texCoord1);\n"
                        "    float da = d.a * (1.0 - s.a);\n"
                        "    float a = s.a + da;\n"
                        "    gl_FragColor = vec4((s.rgb + d.rgb * da) / max(a, 0.001), a);\n"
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
                        "    s = vec4(min(s.rgb * tint.rgb * 1.9921875, s.aaa), s.a) * tint.a;\n"
                        "    gl_FragColor = vec4(s.rgb / max(s.a, 0.001), s.a);\n"
                        "}",
                        1, 0);
            // 0x80 in a channel changes nothing
            for(auto *m : { method, onCleared }) m->SetParameterColor4B(m->EnumParameterID("tint"), tint);
            submit(method, layer, clip, src, tris, opacity, onCleared);
        }

        // Changes the colours of dst below the triangles by src, a premultiplied picture.
        // What dst covers stays as it is.
        static void blendColours(tTVPBaseBitmap *dst, const tTVPRect &clip, const tTVPBaseBitmap *src,
                                 const EmoteTriangles &tris, int opacity, int mode) {
            static std::map<int, iTVPRenderMethod *> methods;
            auto &method = methods[mode];
            if(!method) {
                const std::string name = "EmoteBlend" + std::to_string(mode);
                const std::string script = std::string("uniform float opacity;\n"
                    "vec3 change(vec3 d, vec3 s) { ") + formula(mode) + " }\n"
                    "void main() {\n"
                    "    vec4 s = texture2D(tex0, v_texCoord0) * opacity;\n"
                    "    vec4 d = texture2D(tex1, v_texCoord1);\n"
                    "    vec3 c = change(d.rgb / max(d.a, 0.001), s.rgb / max(s.a, 0.001));\n"
                    "    gl_FragColor = vec4(mix(d.rgb, clamp(c, 0.0, 1.0) * d.a, s.a), d.a);\n"
                    "}";
                method = compile(name.c_str(), script.c_str(), 2, RENDER_METHOD_FLAG_TARGET_AS_INPUT);
            }
            submit(method, dst, clip, src, tris, opacity);
        }

        // Shows other where the triangles of shape are opaque. other lies as dst does.
        static void replaceBelow(tTVPBaseBitmap *dst, const tTVPRect &clip, const tTVPBaseBitmap *shape,
                                 const EmoteTriangles &tris, const tTVPBaseBitmap *other, int opacity) {
            static iTVPRenderMethod *method =
                compile("EmoteReplaceBelow",
                        "uniform float opacity;\n"
                        "void main() {\n"
                        "    float a = texture2D(tex0, v_texCoord0).a * opacity;\n"
                        "    gl_FragColor = mix(texture2D(tex2, v_texCoord2), texture2D(tex1, v_texCoord1), a);\n"
                        "}",
                        3, RENDER_METHOD_FLAG_TARGET_AS_INPUT);
            submit(method, dst, clip, shape, tris, opacity, nullptr, other);
        }

        // A premultiplied picture without blending: cells and samples for effects.
        static void copyTriangles(tTVPBaseBitmap *dst, const tTVPRect &clip, const tTVPBaseBitmap *src,
                                  const EmoteTriangles &tris) {
            static iTVPRenderMethod *method =
                compile("EmoteCopy", kScaleShader, 1, 0)->SetBlendFuncSeparate(kFuncAdd, kOne, kZero, kOne, kZero);
            submit(method, dst, clip, src, tris, 255);
        }

        // Mean of several copies of src, each shifted by one of the offsets (at most 7).
        static void average(tTVPBaseBitmap *dst, const tTVPRect &area, const tTVPBaseBitmap *src,
                            const std::vector<tTVPPointD> &offsets) {
            static std::map<size_t, iTVPRenderMethod *> methods;
            const size_t n = offsets.size();
            auto &method = methods[n];
            if(!method) {
                std::string script = "void main() { gl_FragColor = (";
                for(size_t i = 0; i < n; ++i) {
                    const auto k = std::to_string(i);
                    script += (i ? " + " : "") + ("texture2D(tex" + k + ", v_texCoord" + k + ")");
                }
                script += ") / " + std::to_string(n) + ".0; }";
                method = compile(("EmoteAverage" + std::to_string(n)).c_str(), script.c_str(), static_cast<int>(n), 0)
                             ->SetBlendFuncSeparate(kFuncAdd, kOne, kZero, kOne, kZero);
            }
            const EmoteTriangles quad = rectTriangles(area, 0, 0);
            std::vector<std::vector<tTVPPointD>> from(n, quad.src);
            std::vector<tRenderTexQuadArray::Element> textures;
            iTVPTexture2D *target = dst->GetTextureForRender(true, &area);
            for(size_t i = 0; i < n; ++i) {
                for(auto &p : from[i]) {
                    p.x += offsets[i].x;
                    p.y += offsets[i].y;
                }
                textures.emplace_back(src->GetTexture(), from[i].data());
            }
            TVPGetRenderManager()->OperateTriangles(method, quad.triangleCount(), target, nullptr, area,
                                                    quad.dst.data(), tRenderTexQuadArray(textures.data(), n));
        }

    private:
        static const char *formula(int mode) {
            using namespace core;
            switch(mode) {
                case kBlendAdd:
                case kBlendLinearDodge: return "return d + s;";
                case kBlendBurn:
                case kBlendBurn5:
                case kBlendLinearBurn: return "return d + s - 1.0;";
                case kBlendMultiply: return "return d * s;";
                case kBlendScreen: return "return d + s - d * s;";
                case kBlendOverlay:
                    return "return mix(2.0 * d * s, 1.0 - 2.0 * (1.0 - d) * (1.0 - s), step(0.5, d));";
                case kBlendHardLight:
                    return "return mix(2.0 * d * s, 1.0 - 2.0 * (1.0 - d) * (1.0 - s), step(0.5, s));";
                case kBlendSoftLight:
                    return "return pow(max(d, 0.0001), mix(2.0 * (1.0 - s), 0.5 / max(s, 0.001), step(0.5, s)));";
                case kBlendColorDodge: return "return d / max(1.0 - s, 0.0001);";
                case kBlendColorBurn: return "return 1.0 - (1.0 - d) / max(s, 0.0001);";
                case kBlendLighten: return "return max(d, s);";
                case kBlendDarken: return "return min(d, s);";
                case kBlendDifference: return "return abs(d - s);";
                case kBlendExclusion: return "return d + s - 2.0 * d * s;";
                // bitmaps hold blue in the first channel
                case kBlendGray: return "return dot(d, vec3(0.114478, 0.586611, 0.298912)) * s;";
                default: return "return s;";
            }
        }

        // OpenGL blend enums, spelled out so plugins need no GL headers.
        enum : int {
            kZero = 0,
            kOne = 1,
            kSrcAlpha = 0x0302,
            kOneMinusSrcAlpha = 0x0303,
            kFuncAdd = 0x8006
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
                           const tTVPBaseBitmap *src, const EmoteTriangles &tris, int opacity,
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
                TVPGetRenderManager()->OperateTriangles(method, tris.triangleCount(), target, nullptr,
                                                        clip, tris.dst.data(), tRenderTexQuadArray(both));
                return;
            }
            const tRenderTexQuadArray::Element srcTex[] = {
                tRenderTexQuadArray::Element(src->GetTexture(), tris.src.data())
            };
            TVPGetRenderManager()->OperateTriangles(method, tris.triangleCount(), target, nullptr,
                                                    clip, tris.dst.data(),
                                                    tRenderTexQuadArray(srcTex));
        }
    };

} // namespace motion
