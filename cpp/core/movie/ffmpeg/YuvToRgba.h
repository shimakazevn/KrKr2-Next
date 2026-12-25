// Pictures of films from YUV 4:2:0 (8 bit, 16...235) to RGBA, with the numbers of ITU-R BT.601 as libswscale takes them by default. The FFmpeg of this project is
// built without its assembler code, and its way in C took most of the time of a picture on a phone.
#pragma once
#include <algorithm>
#include <cstdint>
#if defined(__ARM_NEON) && defined(__aarch64__)
#include <arm_neon.h>
#define KRMOVIE_YUV_NEON 1
#endif

namespace krmovie {
    // (a * b * 2 + 2^15) >> 16, as vqrdmulh
    inline int yuvPart(int a, int b) { return (a * b * 2 + 32768) >> 16; }
    constexpr int kYuvY = 9539, kYuvRV = 6537, kYuvGU = 1605, kYuvGV = 3330, kYuvBU = 8263; // 1.1644 / 4, the others / 8, by 2^15

    inline void yuvRow(const uint8_t *y, const uint8_t *u, const uint8_t *v, uint8_t *to, int from, int width) {
        const auto byte = [](int x) { return static_cast<uint8_t>(std::clamp((x + 8) >> 4, 0, 255)); };
        for(int x = from; x < width; ++x) {
            const int l = yuvPart((y[x] - 16) * 64, kYuvY), cu = (u[x >> 1] - 128) * 128, cv = (v[x >> 1] - 128) * 128;
            uint8_t *p = to + x * 4;
            p[0] = byte(l + yuvPart(cv, kYuvRV));
            p[1] = byte(l - yuvPart(cu, kYuvGU) - yuvPart(cv, kYuvGV));
            p[2] = byte(l + yuvPart(cu, kYuvBU));
            p[3] = 255;
        }
    }

    inline void yuv420ToRgba(const uint8_t *const from[3], const int stride[3], uint8_t *to, int toStride, int width, int height) {
        for(int row = 0; row < height; ++row, to += toStride) {
            const uint8_t *y = from[0] + static_cast<ptrdiff_t>(row) * stride[0], *u = from[1] + static_cast<ptrdiff_t>(row >> 1) * stride[1], *v = from[2] + static_cast<ptrdiff_t>(row >> 1) * stride[2];
            int x = 0;
#ifdef KRMOVIE_YUV_NEON
            for(; x + 16 <= width; x += 16) {
                const uint8x16_t yy = vld1q_u8(y + x);
                const int16x8_t cu = vshlq_n_s16(vreinterpretq_s16_u16(vsubl_u8(vld1_u8(u + x / 2), vdup_n_u8(128))), 7), cv = vshlq_n_s16(vreinterpretq_s16_u16(vsubl_u8(vld1_u8(v + x / 2), vdup_n_u8(128))), 7);
                const int16x8_t r = vqrdmulhq_n_s16(cv, kYuvRV), g = vaddq_s16(vqrdmulhq_n_s16(cu, kYuvGU), vqrdmulhq_n_s16(cv, kYuvGV)), b = vqrdmulhq_n_s16(cu, kYuvBU);
                const auto light = [](uint8x8_t part) { return vqrdmulhq_n_s16(vshlq_n_s16(vreinterpretq_s16_u16(vsubl_u8(part, vdup_n_u8(16))), 6), kYuvY); };
                const int16x8_t low = light(vget_low_u8(yy)), high = light(vget_high_u8(yy));
                uint8x16x4_t out;
                out.val[0] = vcombine_u8(vqrshrun_n_s16(vaddq_s16(low, vzip1q_s16(r, r)), 4), vqrshrun_n_s16(vaddq_s16(high, vzip2q_s16(r, r)), 4));
                out.val[1] = vcombine_u8(vqrshrun_n_s16(vsubq_s16(low, vzip1q_s16(g, g)), 4), vqrshrun_n_s16(vsubq_s16(high, vzip2q_s16(g, g)), 4));
                out.val[2] = vcombine_u8(vqrshrun_n_s16(vaddq_s16(low, vzip1q_s16(b, b)), 4), vqrshrun_n_s16(vaddq_s16(high, vzip2q_s16(b, b)), 4));
                out.val[3] = vdupq_n_u8(255);
                vst4q_u8(to + x * 4, out);
            }
#endif
            yuvRow(y, u, v, to, x, width);
        }
    }
} // namespace krmovie
