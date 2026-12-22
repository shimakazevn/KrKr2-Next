//
// Created by LiDon on 2025/9/14.
//
#pragma once

#include <cstdint>

struct EMoteCTX {
    std::uint32_t key[4];
    std::uint32_t v;
    std::uint32_t count;
};

inline void init_emote_ctx(EMoteCTX *ctx, const std::uint32_t key[4]) {
    ctx->key[0] = key[0];
    ctx->key[1] = key[1];
    ctx->key[2] = key[2];
    ctx->key[3] = key[3];
    ctx->v = 0;
    ctx->count = 0;
}


inline void emote_decrypt(EMoteCTX *ctx, std::uint8_t *data,
                          std::uint32_t size) {
    for(std::uint32_t i = 0; i < size; i++) {
        // Not every 4 bytes: the next key word is drawn as soon as the rest of
        // the current one is zero. Counting bytes desyncs on long (PSBv2) bodies.
        if(ctx->v == 0) {
            std::uint32_t b = ctx->key[3];
            std::uint32_t a = ctx->key[0] ^ (ctx->key[0] << 11);
            ctx->key[0] = ctx->key[1];
            ctx->key[1] = ctx->key[2];
            std::uint32_t c = a ^ b ^ ((a ^ (b >> 11)) >> 8);
            ctx->key[2] = b;
            ctx->key[3] = c;
            ctx->v = c;
            ctx->count = 4;
        }

        data[i] ^= static_cast<std::uint8_t>(ctx->v & 0xFF);
        ctx->v >>= 8;
        ctx->count--;
    }
}
