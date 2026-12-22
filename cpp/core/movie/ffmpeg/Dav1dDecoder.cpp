//
// AV1 decoder for the bundled FFmpeg 3.3, which can read AV1 from Matroska
// files but has no decoder for it. The movies of the mobile asset pack
// (mobile/asset_pack) are 10 bit AV1.
//
#include "Dav1dDecoder.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>

#include <dav1d/dav1d.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
}

namespace {
    struct Dav1dPriv {
        Dav1dContext *ctx;
    };

    AVPixelFormat pixelFormat(const Dav1dPicture &p) {
        switch(p.p.layout) {
            case DAV1D_PIXEL_LAYOUT_I400:
                return AV_PIX_FMT_GRAY8;
            case DAV1D_PIXEL_LAYOUT_I420:
                return p.seq_hdr->color_range ? AV_PIX_FMT_YUVJ420P
                                              : AV_PIX_FMT_YUV420P;
            case DAV1D_PIXEL_LAYOUT_I422:
                return AV_PIX_FMT_YUV422P;
            case DAV1D_PIXEL_LAYOUT_I444:
                return AV_PIX_FMT_YUV444P;
        }
        return AV_PIX_FMT_NONE;
    }

    // The renderers only know 8 bit pictures. A small ordered dither keeps the
    // smooth gradients of the 10 (or 12) bit source from showing bands.
    void copyHighDepth(uint8_t *dst, int dstStride, const uint8_t *src,
                       ptrdiff_t srcStride, int w, int h, int shift) {
        static constexpr unsigned kDither[2][2] = { { 0, 2 }, { 3, 1 } };
        for(int y = 0; y < h; ++y) {
            const auto *s = reinterpret_cast<const uint16_t *>(src);
            const unsigned d0 = kDither[y & 1][0] << (shift - 2);
            const unsigned d1 = kDither[y & 1][1] << (shift - 2);
            for(int x = 0; x < w; ++x)
                dst[x] = static_cast<uint8_t>(std::min(
                    255u, (s[x] + ((x & 1) ? d1 : d0)) >> shift));
            dst += dstStride;
            src += srcStride;
        }
    }

    int decoderInit(AVCodecContext *avctx) {
        auto *priv = static_cast<Dav1dPriv *>(avctx->priv_data);
        Dav1dSettings s;
        dav1d_default_settings(&s);
        s.n_threads = std::max(1, std::min(avctx->thread_count, 4));
        s.max_frame_delay = 1; // one picture out for every packet in
        s.logger.callback = nullptr;
        return dav1d_open(&priv->ctx, &s) < 0 ? AVERROR(ENOMEM) : 0;
    }

    int decoderClose(AVCodecContext *avctx) {
        auto *priv = static_cast<Dav1dPriv *>(avctx->priv_data);
        if(priv->ctx)
            dav1d_close(&priv->ctx);
        return 0;
    }

    void decoderFlush(AVCodecContext *avctx) {
        dav1d_flush(static_cast<Dav1dPriv *>(avctx->priv_data)->ctx);
    }

    int outputPicture(AVCodecContext *avctx, AVFrame *frame,
                      const Dav1dPicture &pic) {
        const AVPixelFormat format = pixelFormat(pic);
        if(format == AV_PIX_FMT_NONE)
            return AVERROR_PATCHWELCOME;
        avctx->pix_fmt = format;
        avctx->width = avctx->coded_width = pic.p.w;
        avctx->height = avctx->coded_height = pic.p.h;
        avctx->color_range =
            pic.seq_hdr->color_range ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
        avctx->colorspace = static_cast<AVColorSpace>(pic.seq_hdr->mtrx);

        frame->format = format;
        frame->width = pic.p.w;
        frame->height = pic.p.h;
        const int r = av_frame_get_buffer(frame, 32);
        if(r < 0)
            return r;
        const bool subX = pic.p.layout == DAV1D_PIXEL_LAYOUT_I420 ||
            pic.p.layout == DAV1D_PIXEL_LAYOUT_I422;
        const bool subY = pic.p.layout == DAV1D_PIXEL_LAYOUT_I420;
        const int planes = pic.p.layout == DAV1D_PIXEL_LAYOUT_I400 ? 1 : 3;
        for(int i = 0; i < planes; ++i) {
            const int w = i && subX ? (pic.p.w + 1) >> 1 : pic.p.w;
            const int h = i && subY ? (pic.p.h + 1) >> 1 : pic.p.h;
            const auto *src = static_cast<const uint8_t *>(pic.data[i]);
            const ptrdiff_t stride = pic.stride[i ? 1 : 0];
            if(pic.p.bpc == 8)
                av_image_copy_plane(frame->data[i], frame->linesize[i], src,
                                    static_cast<int>(stride), w, h);
            else
                copyHighDepth(frame->data[i], frame->linesize[i], src, stride,
                              w, h, pic.p.bpc - 8);
        }
        frame->key_frame =
            pic.frame_hdr->frame_type == DAV1D_FRAME_TYPE_KEY ? 1 : 0;
        frame->pict_type =
            frame->key_frame ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_P;
        frame->sample_aspect_ratio = avctx->sample_aspect_ratio;
        frame->color_range = avctx->color_range;
        frame->colorspace = avctx->colorspace;
        frame->reordered_opaque = avctx->reordered_opaque;
        frame->pts = pic.m.timestamp;
        frame->pkt_pts = pic.m.timestamp;
        return 0;
    }

    int decoderDecode(AVCodecContext *avctx, void *out, int *gotFrame,
                      AVPacket *pkt) {
        Dav1dContext *ctx = static_cast<Dav1dPriv *>(avctx->priv_data)->ctx;
        *gotFrame = 0;
        Dav1dData data{};
        if(pkt->size > 0) {
            uint8_t *buf = dav1d_data_create(&data, pkt->size);
            if(!buf)
                return AVERROR(ENOMEM);
            std::memcpy(buf, pkt->data, pkt->size);
            data.m.timestamp = pkt->pts;
            data.m.duration = pkt->duration;
        }

        Dav1dPicture pic{};
        int result = pkt->size;
        bool have = false;
        for(;;) {
            if(data.sz > 0) {
                const int r = dav1d_send_data(ctx, &data);
                if(r < 0 && r != DAV1D_ERR(EAGAIN)) {
                    result = AVERROR_INVALIDDATA;
                    break;
                }
            }
            Dav1dPicture next{};
            const int r = dav1d_get_picture(ctx, &next);
            if(r == 0) {
                // The caller takes one picture per packet: keep the latest.
                if(have)
                    dav1d_picture_unref(&pic);
                pic = next; // takes over the reference
                have = true;
                if(pkt->size == 0)
                    break; // draining: one at a time
            } else if(r != DAV1D_ERR(EAGAIN)) {
                result = AVERROR_INVALIDDATA;
                break;
            } else if(data.sz == 0) {
                break;
            }
        }
        if(data.sz > 0)
            dav1d_data_unref(&data);
        if(have) {
            if(result >= 0) {
                const int r =
                    outputPicture(avctx, static_cast<AVFrame *>(out), pic);
                if(r < 0)
                    result = r;
                else
                    *gotFrame = 1;
            }
            dav1d_picture_unref(&pic);
        }
        return result;
    }
} // namespace

void TVPRegisterDav1dDecoder() {
    static AVCodec codec{};
    if(codec.name)
        return;
    codec.name = "libdav1d";
    codec.long_name = "dav1d AV1 decoder by VideoLAN";
    codec.type = AVMEDIA_TYPE_VIDEO;
    codec.id = AV_CODEC_ID_AV1;
    codec.capabilities = AV_CODEC_CAP_DELAY | AV_CODEC_CAP_AUTO_THREADS;
    codec.priv_data_size = sizeof(Dav1dPriv);
    codec.init = decoderInit;
    codec.close = decoderClose;
    codec.decode = decoderDecode;
    codec.flush = decoderFlush;
    avcodec_register(&codec);
}
