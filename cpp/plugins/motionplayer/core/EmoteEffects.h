//
// EmoteEffects.h — the ways a layer changes what lies below it.
//
// Arithmetic of the shaders PS_BBM_00000 to PS_BBM_00012 and PS_FILTERING_00000 and of
// 0x1004bf00, 0x1004c240, 0x1002fa80 of emoteplayer.dll. Colours are 0 to 1.
//
#pragma once

#include <algorithm>
#include <cmath>

namespace motion::core {

    // "bm" of a keyframe without its flags (& 0xFF0F)
    enum EmoteBlend : int {
        kBlendNormal = 0,
        kBlendAdd = 1,
        kBlendBurn = 2,
        kBlendMultiply = 3,
        kBlendScreen = 4,
        kBlendBurn5 = 5,
        kBlendPixelate = 6, // drawn last; shows the coarse picture of the whole target
        kBlendLinearDodge = 0x100,
        kBlendLinearBurn = 0x101,
        kBlendOverlay = 0x102,
        kBlendHardLight = 0x103,
        kBlendSoftLight = 0x104,
        kBlendColorDodge = 0x105,
        kBlendColorBurn = 0x106,
        kBlendLighten = 0x107,
        kBlendDarken = 0x108,
        kBlendDifference = 0x109,
        kBlendExclusion = 0x10A,
        kBlendGray = 0x10B,
        kBlendMosaic = 0x10C,
        kBlendBlur = 0x10D,
    };

    // One colour channel d below a layer of colour s, before the alpha of the layer. Compared
    // with the original for every mode, see PORT_STATUS.md.
    inline float emoteBlend(int mode, float d, float s) {
        switch(mode) {
            case kBlendAdd:
            case kBlendLinearDodge: return std::min(1.0f, d + s);
            case kBlendBurn: return std::max(0.0f, d - s);
            case kBlendBurn5:
            case kBlendLinearBurn: return std::max(0.0f, d + s - 1.0f);
            case kBlendMultiply: return d * s;
            case kBlendScreen: return d + s - d * s;
            case kBlendOverlay: return d < 0.5f ? 2.0f * d * s : 1.0f - 2.0f * (1.0f - d) * (1.0f - s);
            case kBlendHardLight: return s < 0.5f ? 2.0f * d * s : 1.0f - 2.0f * (1.0f - d) * (1.0f - s);
            case kBlendSoftLight:
                return std::pow(std::max(d, 0.0f), s < 0.5f ? 2.0f * (1.0f - s) : 0.5f / s);
            case kBlendColorDodge: return std::min(1.0f, d / std::max(1e-21f, 1.0f - s));
            case kBlendColorBurn: return std::max(0.0f, 1.0f - (1.0f - d) / std::max(1e-21f, s));
            case kBlendLighten: return std::max(d, s);
            case kBlendDarken: return std::min(d, s);
            case kBlendDifference: return std::fabs(d - s);
            case kBlendExclusion: return d + s - 2.0f * d * s;
            default: return s;
        }
    }

    // The same with the alpha of the layer: two modes scale the layer first and cut off after that.
    inline float emoteBlend(int mode, float d, float s, float a) {
        if(mode == kBlendAdd) return std::min(1.0f, d + s * a);
        if(mode == kBlendBurn5) return std::max(0.0f, d - (1.0f - s) * a);
        return d + (emoteBlend(mode, d, s) - d) * a;
    }
    // Five modes do the same with the alpha below (d) and that of the picture before its opacity (s), so
    // two of them draw on what is transparent. The others keep what is there.
    inline float emoteBlendAlpha(int mode, float d, float s) {
        switch(mode) {
            case kBlendLinearDodge: return std::min(1.0f, d + s);
            case kBlendLighten: return std::max(d, s);
            case kBlendBurn:
            case kBlendLinearBurn: return std::max(0.0f, d + s - 1.0f);
            case kBlendGray: return d * s;
            default: return d;
        }
    }

    inline float emoteGray(float r, float g, float b) { return 0.298912f * r + 0.586611f * g + 0.114478f * b; }

    // Side of a mosaic cell in pixels of a target of w x h. param: cells along the longer
    // side, or the side itself when negative.
    inline double emoteMosaicCell(double w, double h, double param) {
        return param >= 0.0 ? std::ceil(std::max(w, h) / std::max(1.0, param)) : -param;
    }

    // Cells of kBlendPixelate. division: cells across the target.
    inline void emotePixelateCell(int w, int h, int division, double &cellW, double &cellH) {
        division = std::max(1, division);
        cellW = static_cast<double>(w) / division;
        cellH = static_cast<double>(h) / std::max(1, h * division / std::max(1, w));
    }

    // The original makes the picture small and large again in steps of 1/65536 that are rounded down. Where cells do not come out even, a middle
    // that would lie on the border of two pixels therefore falls to the first one. What is to be taken off the middle, in pixels.
    inline double emotePixelateLean(int size, int cells) {
        return cells > 0 && (static_cast<long long>(size) << 16) % cells ? 1.0 / 256 : 0.0;
    }

    inline int emoteBlurRadius(double w, double h, double param) {
        return std::max(0, (static_cast<int>(std::max(w, h) * param) - 1) / 2);
    }

} // namespace motion::core
