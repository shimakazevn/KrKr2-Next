#include "KRMovieLayer.h"
#include "VideoCodec.h"
#include "LayerBitmapIntf.h"
#include "Application.h"
#include "VideoOvlImpl.h"

extern "C" {
#include "libswscale/swscale.h"
}

NS_KRMOVIE_BEGIN

VideoPresentLayer::~VideoPresentLayer() {
    TVPRemoveContinuousEventHook(this);
    StopPlayer(); // its threads call AddVideoPicture() of this class
}

MoviePlayerLayer::~MoviePlayerLayer() { StopPlayer(); } // and OnPlayEvent()

tTVPBaseTexture *VideoPresentLayer::GetFrontBuffer() {
    BitmapPicture pic;
    if(!m_pictures.pop(pic)) {
        return nullptr;
    }
    FrameMove();
    int n = m_nCurBmpBuff;
    m_nCurBmpBuff = !m_nCurBmpBuff;
    if(!pic.data[0] || !m_BmpBits[n]) {
        return nullptr;
    }
    m_BmpBits[n]->Update(pic.data[0], pic.width * 4, 0, 0, pic.width,
                         pic.height);
    return m_BmpBits[n];
}

void VideoPresentLayer::SetVideoBuffer(tTVPBaseTexture *buff1,
                                       tTVPBaseTexture *buff2, long size) {
    m_BmpBits[0] = buff1;
    m_BmpBits[1] = buff2;
    m_nCurBmpBuff = 0;
    //	TVPAddContinuousEventHook(this);
}

void VideoPresentLayer::OnContinuousCallback(tjs_uint64 tick) {
    if(!m_pictures.used() || !m_pPlayer)
        return;
    const double now = m_pPlayer->GetClock() / DVD_TIME_BASE;
    bool due = false;
    m_pictures.peek([&](const BitmapPicture &next) { due = next.pts <= now; });
    if(!due) // present in future
        return;
    OnPlayEvent(KRMovieEvent::Update, nullptr);
}

int VideoPresentLayer::AddVideoPicture(DVDVideoPicture &pic, int index) {
    // from other thread
    if(pic.format != RENDER_FMT_YUV420P)
        return -2;
    if(pic.pts == DVD_NOPTS_VALUE)
        return 0;

    const uint64_t epoch = m_pictures.epoch();
    if(m_pictures.used() >= MAX_BUFFER_COUNT)
        return -1; // the caller tries again until it is told to stop

    int width = pic.iWidth, height = pic.iHeight;

    uint8_t *data = (uint8_t *)TJSAlignedAlloc(width * height * 4, 4);
    int datasize = width * 4;

    img_convert_ctx = sws_getCachedContext(
        img_convert_ctx, width, height, AV_PIX_FMT_YUV420P, width, height,
        AV_PIX_FMT_RGBA, /*sws_flags*/ SWS_FAST_BILINEAR, nullptr, nullptr,
        nullptr);
    assert(img_convert_ctx);
    int processed = sws_scale(img_convert_ctx, pic.data, pic.iLineSize, 0,
                              pic.iHeight, &data, &datasize);

    BitmapPicture picbuf;
    picbuf.width = width;
    picbuf.height = height;
    picbuf.data[0] = data;
    picbuf.pts = pic.pts / DVD_TIME_BASE;
    // An old one counts as shown: with -1 it would be sent again.
    const int room = m_pictures.push(picbuf, epoch);
    return room == m_pictures.kOld ? 0 : room;
}

void MoviePlayerLayer::BuildGraph(tTJSNI_VideoOverlay *callbackwin,
                                  IStream *stream, const tjs_char *streamname,
                                  const tjs_char *type, uint64_t size) {
    m_pCallbackWin = callbackwin;
    m_pPlayer->SetCallback([this](auto &&PH1, auto &&PH2) {
        OnPlayEvent(std::forward<decltype(PH1)>(PH1),
                    std::forward<decltype(PH2)>(PH2));
    });
    m_pPlayer->OpenFromStream(stream, streamname, type, size);
}

void MoviePlayerLayer::OnPlayEvent(KRMovieEvent msg, void *p) {
    if(msg == KRMovieEvent::Update) {
        NativeEvent ev(WM_GRAPHNOTIFY);
        ev.WParam = EC_UPDATE;
        int frame;
        GetFrame(&frame);
        ev.LParam = frame;
        m_pCallbackWin->WndProc(ev); // in the same thread
    } else if(msg == KRMovieEvent::Ended) {
        NativeEvent ev(WM_GRAPHNOTIFY);
        ev.WParam = EC_COMPLETE;
        ev.LParam = 0;
        m_pCallbackWin->PostEvent(ev);
    }
}

void MoviePlayerLayer::Play() {
    inherit::Play();
    TVPAddContinuousEventHook(this);
}

NS_KRMOVIE_END
