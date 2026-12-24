//
// MotionPixels.h — pixels of a model as 4 bytes each.
//
// A8L8: NOT checked with emoteplayer.dll, which knows no "texture" and no "type" and reads 4 bytes for each pixel of an icon.
// Done as the engine does it for ordinary pictures (PSBMedia.cpp): first the grey value, then alpha.
//
// DXT5: NOT checked with emoteplayer.dll, which shows the bytes of the blocks as pixels. Done as the public description of BC3 says, each
// value rounded to the nearest one, on the CPU: phones cannot read it on the graphics card, and so all of them show the same.
//
#pragma once

#include <cstddef>
#include <cstdint>

namespace motion::core {

    // grey, alpha -> grey, grey, grey, alpha. Straight alpha, nothing is rounded.
    inline void motionFromA8L8(const uint8_t *from, size_t count, uint8_t *to) {
        for(size_t i = 0; i < count; ++i, from += 2, to += 4) {
            to[0] = to[1] = to[2] = from[0];
            to[3] = from[1];
        }
    }

    // Blocks of 4 x 4 pixels, 16 bytes each; those at the right and lower edge may lie partly outside.
    inline size_t motionBlocks(int width, int height) { return static_cast<size_t>((width + 3) / 4) * static_cast<size_t>((height + 3) / 4); }

    // Of motionBlocks() * 16 bytes: blue, green, red, alpha for each pixel, as RGBA8 lies in the file. Straight alpha.
    inline void motionFromDXT5(const uint8_t *from, int width, int height, uint8_t *to) {
        for(int top = 0; top < height; top += 4) {
            for(int left = 0; left < width; left += 4, from += 16) {
                const unsigned a0 = from[0], a1 = from[1];
                uint8_t alpha[8] = { from[0], from[1] };
                if(a0 > a1) {
                    for(unsigned i = 1; i < 7; ++i) alpha[i + 1] = static_cast<uint8_t>(((7 - i) * a0 + i * a1 + 3) / 7);
                } else {
                    for(unsigned i = 1; i < 5; ++i) alpha[i + 1] = static_cast<uint8_t>(((5 - i) * a0 + i * a1 + 2) / 5);
                    alpha[6] = 0, alpha[7] = 255;
                }
                uint8_t colour[4][3];
                for(int k = 0; k < 2; ++k) {
                    const unsigned c = from[8 + 2 * k] | from[9 + 2 * k] << 8, r = c >> 11, g = c >> 5 & 63, b = c & 31;
                    colour[k][0] = static_cast<uint8_t>(b << 3 | b >> 2);
                    colour[k][1] = static_cast<uint8_t>(g << 2 | g >> 4);
                    colour[k][2] = static_cast<uint8_t>(r << 3 | r >> 2);
                }
                for(int i = 0; i < 3; ++i) { // always four colours, other than in DXT1
                    colour[2][i] = static_cast<uint8_t>((2 * colour[0][i] + colour[1][i] + 1) / 3);
                    colour[3][i] = static_cast<uint8_t>((colour[0][i] + 2 * colour[1][i] + 1) / 3);
                }
                uint64_t which = 0;
                for(int i = 0; i < 6; ++i) which |= static_cast<uint64_t>(from[2 + i]) << (8 * i);
                for(int y = 0; y < 4; ++y) {
                    for(int x = 0; x < 4; ++x, which >>= 3) {
                        if(left + x >= width || top + y >= height) continue;
                        uint8_t *p = to + (static_cast<size_t>(top + y) * width + left + x) * 4;
                        const uint8_t *c = colour[from[12 + y] >> (2 * x) & 3];
                        p[0] = c[0], p[1] = c[1], p[2] = c[2], p[3] = alpha[which & 7];
                    }
                }
            }
        }
    }

} // namespace motion::core
