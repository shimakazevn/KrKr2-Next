//
// MotionPixels.h — pixels of a model as 4 bytes each.
//
// A8L8: NOT checked with emoteplayer.dll, which knows no "texture" and no "type" and reads 4 bytes for each pixel of an icon.
// Done as the engine does it for ordinary pictures (PSBMedia.cpp): first the grey value, then alpha.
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

} // namespace motion::core
