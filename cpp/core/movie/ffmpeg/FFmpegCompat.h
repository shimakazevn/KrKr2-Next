// The engine was written for FFmpeg 3.3, which Android, iOS and the desktops still build
// (vcpkg/ports/ffmpeg). Switch homebrew brings FFmpeg 7. With the old one everything below
// is the old expression itself; the new one gets the same meaning from its own functions.
#pragma once

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
}

#define KRKR_FFMPEG_NEW (LIBAVCODEC_VERSION_MAJOR >= 60)

#if !KRKR_FFMPEG_NEW

// What a stream says of its codec
#define KRKR_CODECPAR(stream) ((stream)->codec)
#define KRKR_PIXFMT(par) ((par)->pix_fmt)
#define KRKR_CHANNELS(x) ((x)->channels)
#define KRKR_CHANNEL_MASK(x) ((x)->channel_layout)
#define KRKR_CONST_AV // the descriptions that FFmpeg hands out became const

#else

extern "C" {
#include <libavutil/mem.h>
#include <libswresample/swresample.h>
}

#define KRKR_CODECPAR(stream) ((stream)->codecpar)
#define KRKR_PIXFMT(par) ((par)->format)
#define KRKR_CHANNELS(x) ((x)->ch_layout.nb_channels)
#define KRKR_CHANNEL_MASK(x)                                                   \
    ((x)->ch_layout.order == AV_CHANNEL_ORDER_NATIVE ? (x)->ch_layout.u.mask   \
                                                     : 0)
#define KRKR_CONST_AV const

#define FF_INPUT_BUFFER_PADDING_SIZE AV_INPUT_BUFFER_PADDING_SIZE
#define CODEC_CAP_DR1 AV_CODEC_CAP_DR1
// Without any effect in 3.3 already
#define CODEC_FLAG_EMU_EDGE 0
// Decoders take whole packets only
#define CODEC_CAP_TRUNCATED 0
#define CODEC_FLAG_TRUNCATED 0
#define AV_PIX_FMT_VAAPI_VLD AV_PIX_FMT_VAAPI

inline void av_free_packet(AVPacket *packet) { av_packet_unref(packet); }

inline int64_t av_frame_get_best_effort_timestamp(const AVFrame *frame) {
    return frame->best_effort_timestamp;
}

inline int64_t av_get_default_channel_layout(int channels) {
    AVChannelLayout layout{};
    av_channel_layout_default(&layout, channels);
    return layout.order == AV_CHANNEL_ORDER_NATIVE ? (int64_t)layout.u.mask : 0;
}

// |channel| is one bit of a mask; the new functions count the bits instead
inline int av_get_channel_layout_channel_index(uint64_t mask, uint64_t channel) {
    if(!channel || (channel & (channel - 1)) || !(mask & channel))
        return AVERROR(EINVAL);
    int index = 0;
    for(uint64_t below = mask & (channel - 1); below; below &= below - 1)
        ++index;
    return index;
}

inline SwrContext *swr_alloc_set_opts(SwrContext *swr, int64_t outMask,
                                      AVSampleFormat outFormat, int outRate,
                                      int64_t inMask, AVSampleFormat inFormat,
                                      int inRate, int logOffset, void *logCtx) {
    AVChannelLayout out{}, in{};
    if(av_channel_layout_from_mask(&out, outMask) < 0 ||
       av_channel_layout_from_mask(&in, inMask) < 0 ||
       swr_alloc_set_opts2(&swr, &out, outFormat, outRate, &in, inFormat, inRate,
                           logOffset, logCtx) < 0)
        swr_free(&swr);
    return swr;
}

// Gives a packet to the decoder; one without data asks for what it still holds.
inline int KrkrSendPacket(AVCodecContext *ctx, const AVPacket *packet) {
    const bool drain = !packet || packet->size <= 0;
    int result = avcodec_send_packet(ctx, drain ? nullptr : packet);
    if(result == AVERROR_EOF) {
        if(drain)
            return 0; // it was asked before
        avcodec_flush_buffers(ctx); // goes on after the end
        result = avcodec_send_packet(ctx, packet);
    }
    return result;
}

inline int KrkrReceiveFrame(AVCodecContext *ctx, AVFrame *frame, int *got) {
    const int result = avcodec_receive_frame(ctx, frame);
    *got = result >= 0;
    return result == AVERROR(EAGAIN) || result == AVERROR_EOF ? 0 : result;
}

// The caller comes back with what was not used. Frames that wait go first and use nothing,
// so a packet with several frames gives all of them.
inline int avcodec_decode_audio4(AVCodecContext *ctx, AVFrame *frame, int *got,
                                 const AVPacket *packet) {
    int result = KrkrReceiveFrame(ctx, frame, got);
    if(result < 0 || *got)
        return result;
    result = KrkrSendPacket(ctx, packet);
    if(result < 0)
        return result;
    result = KrkrReceiveFrame(ctx, frame, got);
    return result < 0 ? result : packet->size;
}

// The caller does not come back with the same packet: it always has to be taken.
inline int avcodec_decode_video2(AVCodecContext *ctx, AVFrame *frame, int *got,
                                 const AVPacket *packet) {
    *got = 0;
    int result = KrkrSendPacket(ctx, packet);
    if(result == AVERROR(EAGAIN)) { // it is full: one frame out, then again
        result = KrkrReceiveFrame(ctx, frame, got);
        if(result >= 0)
            result = KrkrSendPacket(ctx, packet);
    } else if(result >= 0) {
        result = KrkrReceiveFrame(ctx, frame, got);
    }
    return result < 0 ? result : packet->size;
}

#endif
