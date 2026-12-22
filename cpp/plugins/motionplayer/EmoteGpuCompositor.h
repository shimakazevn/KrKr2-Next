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

#include <vector>

#include "visual/LayerBitmapIntf.h"
#include "visual/RenderManager.h"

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

        // content *= mask.a   (both bitmaps share the same origin)
        static void multiplyByAlpha(tTVPBaseBitmap *content, const tTVPRect &rect,
                                    const tTVPBaseBitmap *mask) {
            static iTVPRenderMethod *method =
                compile("EmoteMaskAlpha", kScaleShader, 1, 0)
                    ->SetBlendFuncSeparate(kFuncAdd, kZero, kSrcAlpha, kZero, kSrcAlpha);
            submit(method, content, rect, mask, rectTriangles(rect, 0, 0), 255);
        }

        // Unscaled premultiplied copy of rect to (x, y) in dst.
        static void copyOver(tTVPBaseBitmap *dst, const tTVPRect &clip, int x, int y,
                             const tTVPBaseBitmap *src, const tTVPRect &rect) {
            drawPremultiplied(dst, clip, src, rectTriangles(rect, x - rect.left, y - rect.top), 255);
        }

        // premultiplied src OVER a straight-alpha Kirikiri layer image
        static void blendToLayer(iTVPBaseBitmap *layer, const tTVPRect &clip,
                                 const tTVPBaseBitmap *src,
                                 const EmoteTriangles &tris, int opacity) {
            static iTVPRenderMethod *method =
                compile("EmotePremulToLayer",
                        "uniform float opacity;\n"
                        "void main() {\n"
                        "    vec4 s = texture2D(tex0, v_texCoord0) * opacity;\n"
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
                        "void main() {\n"
                        "    vec4 s = texture2D(tex0, v_texCoord0) * opacity;\n"
                        "    gl_FragColor = vec4(s.rgb / max(s.a, 0.001), s.a);\n"
                        "}",
                        1, 0);
            submit(method, layer, clip, src, tris, opacity, onCleared);
        }

    private:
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
                           iTVPRenderMethod *onCleared = nullptr) {
            const tTVPRect bounds(0, 0, static_cast<tjs_int>(dst->GetWidth()),
                                  static_cast<tjs_int>(dst->GetHeight()));
            if(tris.triangleCount() == 0 || !TVPIntersectRect(&clip, clip, bounds)) return;

            // The destination keeps its pixels outside the triangles, so it must
            // never be recreated without copying: always ask for a blend target.
            iTVPTexture2D *target = dst->GetTextureForRender(true, &clip);
            if(onCleared && target->IsClearedTransparent()) method = onCleared;
            method->SetParameterOpa(method->EnumParameterID("opacity"), opacity);
            const tRenderTexQuadArray::Element srcTex[] = {
                tRenderTexQuadArray::Element(src->GetTexture(), tris.src.data())
            };
            TVPGetRenderManager()->OperateTriangles(method, tris.triangleCount(), target, nullptr,
                                                    clip, tris.dst.data(),
                                                    tRenderTexQuadArray(srcTex));
        }
    };

} // namespace motion
