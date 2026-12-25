//---------------------------------------------------------------------------
/*
        TVP2 ( T Visual Presenter 2 )  A script authoring tool
        Copyright (C) 2000 W.Dee <dee@kikyou.info> and contributors

        See details of license at "license.txt"
*/
//---------------------------------------------------------------------------
// Base Layer Bitmap implementation
//---------------------------------------------------------------------------
#define _USE_MATH_DEFINES
#include "../PerfSwitch.h"
#include <algorithm>
#include "tjsCommHead.h"

#include <memory>
#include <stdlib.h>
#include <math.h>

#include "LayerBitmapIntf.h"
#include "LayerBitmapImpl.h"
#include "MsgIntf.h"
#include "ComplexRect.h"
#include "tvpgl.h"
#include "tjsHashSearch.h"
#include "EventIntf.h"
#include "SysInitImpl.h"
#include "StorageIntf.h"
#include "DebugIntf.h"
// #include "WindowFormUnit.h"
void TVPInitWindowOptions();
#include "UtilStreams.h"
#include "ConfigManager/IndividualConfigManager.h"

// #include "FontSelectFormUnit.h"

#include "StringUtil.h"
// #include "TVPSysFont.h"
#include "CharacterData.h"
#include "PrerenderedFont.h"
#include "FontSystem.h"
#include "FreeType.h"
#include "FreeTypeFontRasterizer.h"
// #include "GDIFontRasterizer.h"
#include "BitmapBitsAlloc.h"
#include "RenderManager.h"

//---------------------------------------------------------------------------
// prototypes
//---------------------------------------------------------------------------
void TVPClearFontCache();
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// default FONT retrieve function
//---------------------------------------------------------------------------
FontSystem *TVPFontSystem = nullptr;
static tjs_int TVPGlobalFontStateMagic = 0;
// this is for checking global font status' change

enum {
    FONT_RASTER_FREE_TYPE,
    //	FONT_RASTER_GDI,
    FONT_RASTER_EOT
};
static FontRasterizer *TVPFontRasterizers[FONT_RASTER_EOT];
static bool TVPFontRasterizersInit = false;
static tjs_int TVPCurrentFontRasterizers = FONT_RASTER_FREE_TYPE;
// static tjs_int TVPCurrentFontRasterizers = FONT_RASTER_GDI;
void TVPInializeFontRasterizers() {
    if(TVPFontRasterizersInit == false) {
        TVPFontRasterizers[FONT_RASTER_FREE_TYPE] =
            new FreeTypeFontRasterizer();
        //		TVPFontRasterizers[FONT_RASTER_GDI] = new
        // GDIFontRasterizer();

        TVPFontSystem = new FontSystem();
        TVPFontRasterizersInit = true;
    }
}
void TVPUninitializeFontRasterizers() {
    for(tjs_int i = 0; i < FONT_RASTER_EOT; i++) {
        if(TVPFontRasterizers[i]) {
            TVPFontRasterizers[i]->Release();
            TVPFontRasterizers[i] = nullptr;
        }
    }
    if(TVPFontSystem) {
        delete TVPFontSystem;
        TVPFontSystem = nullptr;
    }
}
static tTVPAtExit TVPUninitializeFontRaster(TVP_ATEXIT_PRI_RELEASE,
                                            TVPUninitializeFontRasterizers);

void TVPSetFontRasterizer(tjs_int index) {
    if(TVPCurrentFontRasterizers != index && index >= 0 &&
       index < FONT_RASTER_EOT) {
        TVPCurrentFontRasterizers = index;
        TVPClearFontCache(); // ラスタライザが切り替わる時、キャッシュはクリアしてしまう
        TVPGlobalFontStateMagic++; // ApplyFont が走るようにする
    }
}
tjs_int TVPGetFontRasterizer() { return TVPCurrentFontRasterizers; }
FontRasterizer *GetCurrentRasterizer() {
    return TVPFontRasterizers[TVPCurrentFontRasterizers];
}

//---------------------------------------------------------------------------
#define TVP_CH_MAX_CACHE_COUNT 1300
#define TVP_CH_MAX_CACHE_COUNT_LOW 100
#define TVP_CH_MAX_CACHE_HASH_SIZE 512
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// Pre-rendered font management
//---------------------------------------------------------------------------
tTJSHashTable<ttstr, tTVPPrerenderedFont *> TVPPrerenderedFonts;

//---------------------------------------------------------------------------
// tTVPPrerenderedFontMap
//---------------------------------------------------------------------------
struct tTVPPrerenderedFontMap {
    tTVPFont Font; // mapped font
    tTVPPrerenderedFont *Object; // prerendered font object
};
static std::vector<tTVPPrerenderedFontMap> TVPPrerenderedFontMapVector;
//---------------------------------------------------------------------------
void TVPMapPrerenderedFont(const tTVPFont &font, const ttstr &storage) {
    // map specified font to specified prerendered font
    ttstr fn = TVPSearchPlacedPath(storage);

    // search or retrieve specified storage
    tTVPPrerenderedFont *object;

    tTVPPrerenderedFont **found = TVPPrerenderedFonts.Find(fn);
    if(!found) {
        // not yet exist; create
        object = new tTVPPrerenderedFont(fn);
    } else {
        // already exist
        object = *found;
        object->AddRef();
    }

    // search existing mapped font
    std::vector<tTVPPrerenderedFontMap>::iterator i;
    for(i = TVPPrerenderedFontMapVector.begin();
        i != TVPPrerenderedFontMapVector.end(); i++) {
        if(i->Font == font) {
            // found font
            // replace existing
            i->Object->Release();
            i->Object = object;
            break;
        }
    }
    if(i == TVPPrerenderedFontMapVector.end()) {
        // not found
        tTVPPrerenderedFontMap map;
        map.Font = font;
        map.Object = object;
        TVPPrerenderedFontMapVector.push_back(map); // add
    }

    TVPGlobalFontStateMagic++; // increase magic number

    TVPClearFontCache(); // clear font cache
}
//---------------------------------------------------------------------------
void TVPUnmapPrerenderedFont(const tTVPFont &font) {
    // unmap specified font
    std::vector<tTVPPrerenderedFontMap>::iterator i;
    for(i = TVPPrerenderedFontMapVector.begin();
        i != TVPPrerenderedFontMapVector.end(); i++) {
        if(i->Font == font) {
            // found font
            // replace existing
            i->Object->Release();
            TVPPrerenderedFontMapVector.erase(i);
            TVPGlobalFontStateMagic++; // increase magic number
            TVPClearFontCache();
            return;
        }
    }
}
//---------------------------------------------------------------------------
static void TVPUnmapAllPrerenderedFonts() {
    // unmap all prerendered fonts
    std::vector<tTVPPrerenderedFontMap>::iterator i;
    for(i = TVPPrerenderedFontMapVector.begin();
        i != TVPPrerenderedFontMapVector.end(); i++) {
        i->Object->Release();
    }
    TVPPrerenderedFontMapVector.clear();
    TVPGlobalFontStateMagic++; // increase magic number
}
//---------------------------------------------------------------------------
static tTVPAtExit
    TVPUnmapAllPrerenderedFontsAtExit(TVP_ATEXIT_PRI_PREPARE,
                                      TVPUnmapAllPrerenderedFonts);
//---------------------------------------------------------------------------
static tTVPPrerenderedFont *TVPGetPrerenderedMappedFont(const tTVPFont &font) {
    // search mapped prerendered font
    std::vector<tTVPPrerenderedFontMap>::iterator i;
    for(i = TVPPrerenderedFontMapVector.begin();
        i != TVPPrerenderedFontMapVector.end(); i++) {
        if(i->Font == font) {
            // found font
            // replace existing
            i->Object->AddRef();

            // note that the object is AddRefed
            return i->Object;
        }
    }
    return nullptr;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
typedef tTJSRefHolder<tTVPCharacterData> tTVPCharacterDataHolder;

typedef tTJSHashCache<tTVPFontAndCharacterData, tTVPCharacterDataHolder,
                      tTVPFontHashFunc, TVP_CH_MAX_CACHE_HASH_SIZE>
    tTVPFontCache;
tTVPFontCache TVPFontCache(TVP_CH_MAX_CACHE_COUNT);
//---------------------------------------------------------------------------
void TVPSetFontCacheForLowMem() {
    // set character cache limit
    TVPFontCache.SetMaxCount(TVP_CH_MAX_CACHE_COUNT_LOW);
}
//---------------------------------------------------------------------------
void TVPClearFontCache() { TVPFontCache.Clear(); }
//---------------------------------------------------------------------------
struct tTVPClearFontCacheCallback : public tTVPCompactEventCallbackIntf {
    void OnCompact(tjs_int level) override {
        // Font cache has built-in LRU eviction via tTJSHashCache.
        // Aggressive clearing causes repeated glyph rasterization
        // and heap fragmentation under memory pressure.
    }
} static TVPClearFontCacheCallback;
static bool TVPClearFontCacheCallbackInit = false;
//---------------------------------------------------------------------------
static tTVPCharacterData *TVPGetCharacter(const tTVPFontAndCharacterData &font,
                                          tTVPNativeBaseBitmap *bmp,
                                          tTVPPrerenderedFont *pfont,
                                          tjs_int aofsx, tjs_int aofsy) {
    // returns specified character data.
    // draw a character if needed.

    // compact interface initialization
    if(!TVPClearFontCacheCallbackInit) {
        TVPAddCompactEventHook(&TVPClearFontCacheCallback);
        TVPClearFontCacheCallbackInit = true;
    }

    // make hash and search over cache
    tjs_uint32 hash = tTVPFontCache::MakeHash(font);

    tTVPCharacterDataHolder *ptr =
        TVPFontCache.FindAndTouchWithHash(font, hash);
    if(ptr) {
        // found in the cache
        return ptr->GetObject();
    }

    // not found in the cache

    // look prerendered font
    const tTVPPrerenderedCharacterItem *pitem = nullptr;
    if(pfont)
        pitem = pfont->Find(font.Character);

    if(pitem) {
        // prerendered font
        tTVPCharacterData *data = new tTVPCharacterData();
        data->BlackBoxX = pitem->Width;
        data->BlackBoxY = pitem->Height;
        data->Metrics.CellIncX = pitem->IncX;
        data->Metrics.CellIncY = pitem->IncY;
        data->OriginX = pitem->OriginX + aofsx;
        data->OriginY = -pitem->OriginY + aofsy;

        data->Antialiased = font.Antialiased;

        data->FullColored = false;

        data->Blured = font.Blured;
        data->BlurWidth = font.BlurWidth;
        data->BlurLevel = font.BlurLevel;

        try {
            if(data->BlackBoxX && data->BlackBoxY) {
                // render
                tjs_int newpitch = (((pitem->Width - 1) >> 2) + 1) << 2;
                data->Pitch = newpitch;

                data->Alloc(newpitch * data->BlackBoxY);

                pfont->Retrieve(pitem, data->GetData(), newpitch);
                data->Gray = 256;
                // apply blur
                if(font.Blured)
                    data->Blur(); // nasty ...

                // add to hash table
                tTVPCharacterDataHolder holder(data);
                TVPFontCache.AddWithHash(font, hash, holder);
            }
        } catch(...) {
            data->Release();
            throw;
        }

        return data;
    } else {
        // render font
        tTVPCharacterData *data =
            GetCurrentRasterizer()->GetBitmap(font, aofsx, aofsy);

        // add to hash table
        tTVPCharacterDataHolder holder(data);
        TVPFontCache.AddWithHash(font, hash, holder);
        return data;
    }
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTVPBitmap : internal bitmap object
//---------------------------------------------------------------------------
/*
        important:
        Note that each lines must be started at tjs_uint32 ( 4bytes )
   aligned address. This is the default Windows bitmap allocate
   behavior.
*/
tTVPBitmap::tTVPBitmap(tjs_uint width, tjs_uint height, tjs_uint bpp) {
    // tTVPBitmap constructor

    TVPInitWindowOptions(); // ensure window/bitmap usage options are
                            // initialized

    RefCount = 1;

    Allocate(width, height, bpp); // allocate initial bitmap
}
//---------------------------------------------------------------------------
tTVPBitmap::tTVPBitmap(tjs_uint width, tjs_uint height, tjs_uint bpp,
                       void *bits) {
    // tTVPBitmap constructor
    TVPInitWindowOptions(); // ensure window/bitmap usage options are
                            // initialized

    RefCount = 1;

    BitmapInfo = new BitmapInfomation(width, height, bpp);
    Width = width;
    Height = height;
    PitchBytes = BitmapInfo->GetPitchBytes();
    PitchStep = PitchBytes;

    // set bitmap bits
    try {
        Bits = bits;
        if(bpp == 8) {
            Palette = new tjs_uint[DEFAULT_PALETTE_COUNT];
            ActualPalCount = 0;
        } else {
            Palette = nullptr;
            ActualPalCount = 0;
        }
    } catch(...) {
        delete BitmapInfo;
        BitmapInfo = nullptr;
        throw;
    }
}
//---------------------------------------------------------------------------
tTVPBitmap::~tTVPBitmap() {
    tTVPBitmapBitsAlloc::Free(Bits);
    delete BitmapInfo;
    if(Palette)
        delete Palette;
}
//---------------------------------------------------------------------------
tTVPBitmap::tTVPBitmap(const tTVPBitmap &r) {
    // constructor for cloning bitmap
    TVPInitWindowOptions(); // ensure window/bitmap usage options are
                            // initialized

    RefCount = 1;

    // allocate bitmap which has the same metrics to r
    Allocate(r.GetWidth(), r.GetHeight(), r.GetBPP());

    // copy BitmapInfo
    *BitmapInfo = *r.BitmapInfo;

    // copy Bits
    if(r.Bits)
        memcpy(Bits, r.Bits, r.BitmapInfo->GetImageSize());
    if(r.Palette) {
        memcpy(Palette, r.Palette, sizeof(tjs_uint) * DEFAULT_PALETTE_COUNT);
        ActualPalCount = r.ActualPalCount;
    }

    // copy pitch
    PitchBytes = r.PitchBytes;
    PitchStep = r.PitchStep;
}
//---------------------------------------------------------------------------
void tTVPBitmap::Allocate(tjs_uint width, tjs_uint height, tjs_uint bpp) {
    // allocate bitmap bits
    // bpp must be 8 or 32

    // create BITMAPINFO
    BitmapInfo = new BitmapInfomation(width, height, bpp);

    Width = width;
    Height = height;
    PitchBytes = BitmapInfo->GetPitchBytes();
    PitchStep = PitchBytes;

    // allocate bitmap bits
    try {
        Bits = tTVPBitmapBitsAlloc::Alloc(BitmapInfo->GetImageSize(), width,
                                          height);
        if(bpp == 8) {
            Palette = new tjs_uint[DEFAULT_PALETTE_COUNT];
            ActualPalCount = 0;
        } else {
            Palette = nullptr;
            ActualPalCount = 0;
        }
    } catch(...) {
        delete BitmapInfo;
        BitmapInfo = nullptr;
        throw;
    }
}
//---------------------------------------------------------------------------
void *tTVPBitmap::GetScanLine(tjs_uint l) const {
    if((tjs_int)l >= BitmapInfo->GetHeight()) {
        TVPThrowExceptionMessage(TVPScanLineRangeOver, ttstr((tjs_int)l),
                                 ttstr((tjs_int)BitmapInfo->GetHeight() - 1));
    }

    return l * PitchBytes + (tjs_uint8 *)Bits;
}
//---------------------------------------------------------------------------
void tTVPBitmap::SetPaletteCount(tjs_uint count) {
    if(!Is8bit())
        TVPThrowExceptionMessage(TVPInvalidOperationFor32BPP);
    if(count >= DEFAULT_PALETTE_COUNT)
        TVPThrowExceptionMessage(TJSRangeError);

    ActualPalCount = count;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTVPNativeBaseBitmap
//---------------------------------------------------------------------------
tTVPNativeBaseBitmap::tTVPNativeBaseBitmap(
    /*tjs_uint w, tjs_uint h, tjs_uint bpp*/) {
    TVPInializeFontRasterizers();
    // TVPFontRasterizer->AddRef(); TODO

    // TVPConstructDefaultFont();
    Font = TVPFontSystem->GetDefaultFont();
    PrerenderedFont = nullptr;
    // LogFont = TVPDefaultLOGFONT;
    FontChanged = true;
    GlobalFontState = -1;
    TextWidth = TextHeight = 0;
    // Bitmap = new tTVPBitmap(w, h, bpp);
}
//---------------------------------------------------------------------------
tTVPNativeBaseBitmap::tTVPNativeBaseBitmap(const tTVPNativeBaseBitmap &r) {
    TVPInializeFontRasterizers();
    // TVPFontRasterizer->AddRef(); TODO

    Bitmap = r.GetTexture();
    if(Bitmap)
        Bitmap->AddRef();

    Font = r.Font;
    PrerenderedFont = nullptr;
    // LogFont = TVPDefaultLOGFONT;
    FontChanged = true;
    TextWidth = TextHeight = 0;
}
//---------------------------------------------------------------------------
tTVPNativeBaseBitmap::~tTVPNativeBaseBitmap() {
    DropDeferred();
    if(Bitmap)
        Bitmap->Release();
    if(PrerenderedFont)
        PrerenderedFont->Release();

    // TVPFontRasterizer->Release(); TODO
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::SetCover(iTVPTexture2D *tex, const tTVPRect &rect,
                                    const tTVPPointD *points, bool keepalpha) {
    tex->AddRef(); // before DropDeferred: it may be the same one
    if(keepalpha && (!Glyphs.empty() || (Covered && !Cover.KeepAlpha)))
        DrawDeferred(); // its alpha channel is still needed
    DropDeferred();
    Cover.KeepAlpha = keepalpha;
    Cover.Texture = tex;
    Cover.Rect = rect;
    for(int i = 0; i < 3; i++)
        Cover.Points[i] = points[i];
    Covered = true;
}
//---------------------------------------------------------------------------
bool tTVPNativeBaseBitmap::DropDeferred() const {
    if(!Glyphs.empty()) {
        for(auto &g : Glyphs) {
            if(g.Picture) g.Picture->Release();
            else g.Data->Release();
        }
        Glyphs.clear();
        return true;
    }
    if(!Covered)
        return false;
    Covered = false;
    Cover.Texture->Release();
    Cover.Texture = nullptr;
    return true;
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::DrawDeferred() const {
    // the public face of the bitmap does not change here
    auto *self = const_cast<tTVPNativeBaseBitmap *>(this);
    if(!Glyphs.empty()) {
        std::vector<tGlyphDraw> glyphs;
        glyphs.swap(Glyphs); // from here on GetTexture() returns directly
        iTVPRenderManager *mgr = TVPGetRenderManager();
        std::vector<iTVPRenderManager::tOpacity> before;
        for(auto &g : glyphs) {
            if(g.Picture) {
                iTVPRenderMethod *method = mgr->BorrowRenderMethod(g.Opa, g.HoldAlpha, g.Blend, before); // somebody may be about to draw with it
                tRenderTexRectArray::Element picture[] = { tRenderTexRectArray::Element(g.Picture, g.Src) };
                mgr->OperateRect(method, self->GetTextureForRender(method->IsBlendTarget(), &g.Dest), nullptr, g.Dest, tRenderTexRectArray(picture));
                g.Picture->Release();
                continue;
            }
            g.Method->SetParameterOpa(g.OpaId, g.Opa);
            g.Method->SetParameterColor4B(g.ColorId, g.Color);
            tRenderTexRectArray::Element elm[] = {
                tRenderTexRectArray::Element(g.Data->Texture, g.Src)
            };
            mgr->OperateRect(g.Method,
                             self->GetTextureForRender(
                                 g.Method->IsBlendTarget(), &g.Dest),
                             nullptr, g.Dest, tRenderTexRectArray(elm));
            g.Data->Release();
        }
        iTVPRenderManager::RestoreOpacities(before);
        glyphs.clear();
        glyphs.swap(Glyphs); // keep the memory for the next text
        return;
    }
    Covered = false;
    iTVPTexture2D *tex = Cover.Texture;
    Cover.Texture = nullptr;
    const bool keepalpha = Cover.KeepAlpha;
    if(keepalpha)
        self->Independ();
    else
        self->IndependNoCopy();
    tTVPPointD dst[6], src[6];
    TVPMakeQuad(dst, src, Cover.Points, Cover.Rect);
    iTVPRenderManager *mgr = TVPGetRenderManager();
    tRenderTexQuadArray::Element elm[] = { tRenderTexQuadArray::Element(tex,
                                                                        src) };
    mgr->OperateTriangles(mgr->GetRenderMethod(255, keepalpha, bmCopy), 2, Bitmap,
                          nullptr,
                          tTVPRect(0, 0, (tjs_int)Bitmap->GetWidth(),
                                   (tjs_int)Bitmap->GetHeight()),
                          dst, tRenderTexQuadArray(elm));
    tex->Release();
}
//---------------------------------------------------------------------------
tjs_uint tTVPNativeBaseBitmap::GetWidth() const { return Bitmap->GetWidth(); }
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::SetWidth(tjs_uint w) {
    SetSize(w, Bitmap->GetHeight());
}
//---------------------------------------------------------------------------
tjs_uint tTVPNativeBaseBitmap::GetHeight() const { return Bitmap->GetHeight(); }
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::SetHeight(tjs_uint h) {
    SetSize(Bitmap->GetWidth(), h);
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::SetSize(tjs_uint w, tjs_uint h, bool keepimage) {
    if(w == 0)
        w = 1;
    if(h == 0)
        h = 1;
    if(Bitmap->GetWidth() != w || Bitmap->GetHeight() != h) {
        // create a new bitmap and copy existing bitmap
        iTVPTexture2D *newbitmap;
        if(!keepimage)
            DropDeferred();
        if(keepimage)
            newbitmap = GetRenderManager()->CreateTexture2D(w, h, GetTexture());
        else
            newbitmap = GetRenderManager()->CreateTexture2D(
                nullptr, 0, w, h, Bitmap->GetFormat());
#if 0
		tTVPBitmap *newbitmap = new tTVPBitmap(w, h, Bitmap->GetBPP());

		if(keepimage)
		{
			tjs_int pixelsize = Bitmap->Is32bit() ? 4 : 1;
			tjs_int lh = h < Bitmap->GetHeight() ?
				h : Bitmap->GetHeight();
			tjs_int lw = w < Bitmap->GetWidth() ?
				w : Bitmap->GetWidth();
			tjs_int cs = lw * pixelsize;
			tjs_int i;
			for(i = 0; i < lh; i++)
			{
				void * ds = newbitmap->GetScanLine(i);
				void * ss = Bitmap->GetScanLine(i);

				memcpy(ds, ss, cs);
			}
			if( pixelsize == 1 )
				memcpy(newbitmap->GetPalette(), Bitmap->GetPalette(), sizeof(tjs_uint)*tTVPBitmap::DEFAULT_PALETTE_COUNT);
		}
#endif
        Bitmap->Release();
        Bitmap = newbitmap;

        FontChanged = true;
    }
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::SetSizeAndImageBuffer(tTVPBitmap *bmp) {
    // create a new bitmap and copy existing bitmap
    DropDeferred();
    iTVPTexture2D *newbitmap = GetRenderManager()->CreateTexture2D(bmp);
    Bitmap->Release();
    Bitmap = newbitmap;
    FontChanged = true;
}
//---------------------------------------------------------------------------
tjs_uint tTVPNativeBaseBitmap::GetBPP() const {
    switch(Bitmap->GetFormat()) {
        case TVPTextureFormat::Gray:
            return 8;
        case TVPTextureFormat::RGBA:
            return 32;
        case TVPTextureFormat::RGB:
            return 24;
        default:
            // error !
            return 0;
    }
#if 0
	return Bitmap->GetBPP();
#endif
}
//---------------------------------------------------------------------------
bool tTVPNativeBaseBitmap::Is32BPP() const {
    return Bitmap->GetFormat() != TVPTextureFormat::Gray;
}
//---------------------------------------------------------------------------
bool tTVPNativeBaseBitmap::Is8BPP() const {
    return Bitmap->GetFormat() == TVPTextureFormat::Gray;
}

bool tTVPNativeBaseBitmap::IsOpaque() const {
    return !Covered && Bitmap->IsOpaque(); // a drawn texture never is
}

//---------------------------------------------------------------------------
bool tTVPNativeBaseBitmap::Assign(const tTVPNativeBaseBitmap &rhs) {
    if(this == &rhs)
        return false;
    if(rhs.OnlyCharacters()) {
        std::vector<tGlyphDraw> same(rhs.Glyphs);
        for(auto &g : same) g.Data->AddRef();
        rhs.Bitmap->AddRef(); // drawing on it makes a copy, as long as both have it
        DropDeferred();
        Bitmap->Release();
        Bitmap = rhs.Bitmap;
        Glyphs.swap(same);
        Font = rhs.Font;
        FontChanged = true;
        return true;
    }
    iTVPTexture2D *tex = rhs.GetTexture();
    if(!DropDeferred() && Bitmap == tex)
        return false;

    tex->AddRef();
    Bitmap->Release();
    Bitmap = tex;

    Font = rhs.Font;
    FontChanged = true; // informs internal font information is invalidated

    return true; // changed
}
//---------------------------------------------------------------------------
bool tTVPNativeBaseBitmap::AssignBitmap(const tTVPNativeBaseBitmap &rhs) {
    // assign only bitmap
    if(this == &rhs)
        return false;
    iTVPTexture2D *tex = rhs.GetTexture();
    if(!DropDeferred() && Bitmap == tex)
        return false;

    tex->AddRef();
    Bitmap->Release();
    Bitmap = tex;

    // font information are not copyed
    FontChanged = true; // informs internal font information is invalidated

    return true;
}
bool tTVPNativeBaseBitmap::AssignTexture(iTVPTexture2D *tex) {
    if(!Covered && Bitmap == tex)
        return false;

    tex->AddRef(); // before DropDeferred, which may hold the last reference
    DropDeferred();
    Bitmap->Release();
    Bitmap = tex; // CreateTexture2D(bmp);

    // font information are not copyed
    FontChanged = true; // informs internal font information is invalidated

    return true;
}
//---------------------------------------------------------------------------
const void *tTVPNativeBaseBitmap::GetScanLine(tjs_uint l) const {
    return GetTexture()->GetScanLineForRead(l);
}
//---------------------------------------------------------------------------
void *tTVPNativeBaseBitmap::GetScanLineForWrite(tjs_uint l) {
    Independ();
    return Bitmap->GetScanLineForWrite(l);
}
//---------------------------------------------------------------------------
tjs_int tTVPNativeBaseBitmap::GetPitchBytes() const {
    if(Bitmap)
        return Bitmap->GetPitch();
    return 0;
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::Independ() {
    // sever Bitmap's image sharing
    if(Covered || !Glyphs.empty())
        DrawDeferred();
    if(Bitmap->IsIndependent() && !Bitmap->IsStatic())
        return;
    iTVPTexture2D *newb = GetRenderManager()->CreateTexture2D(
        Bitmap->GetWidth(), Bitmap->GetHeight(), Bitmap);
    Bitmap->Release();
    Bitmap = newb;
    FontChanged = true; // informs internal font information is invalidated
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::IndependForText() {
    // Waiting glyphs mean that nobody has got the texture since the last text.
    if(Glyphs.empty())
        Independ();
}
//---------------------------------------------------------------------------
bool tTVPNativeBaseBitmap::OnlyCharacters() const {
    return !Covered && !Glyphs.empty() && Glyphs.size() <= 32 && Bitmap->IsClearedTransparent() && PERF_SWITCH("putoff", 1) &&
        std::all_of(Glyphs.begin(), Glyphs.end(), [](const tGlyphDraw &g) { return !g.Picture && g.Blend == bmAlphaOnAlpha && g.Opa > 0; });
}
void tTVPNativeBaseBitmap::TakeCharacters(const tTVPNativeBaseBitmap &from, const tTVPRect &src, const tTVPRect &dest) {
    IndependForText();
    for(tGlyphDraw g : from.Glyphs) {
        const tTVPRect was = g.Dest;
        if(!TVPIntersectRect(&g.Dest, was, src)) continue;
        g.Src.left += g.Dest.left - was.left, g.Src.top += g.Dest.top - was.top;
        g.Src.right = g.Src.left + g.Dest.get_width(), g.Src.bottom = g.Src.top + g.Dest.get_height();
        g.Dest.add_offsets(dest.left - src.left, dest.top - src.top);
        g.Data->AddRef();
        Glyphs.push_back(g);
    }
    if(Glyphs.size() >= 4096) DrawDeferred();
}
void tTVPNativeBaseBitmap::PutOff(iTVPTexture2D *picture, const tTVPRect &src, const tTVPRect &dest, int blend, tjs_int opa, bool holdalpha) {
    IndependForText();
    picture->AddRef();
    tGlyphDraw g{};
    g.Opa = opa, g.Src = src, g.Dest = dest, g.Picture = picture, g.Blend = blend, g.HoldAlpha = holdalpha;
    Glyphs.push_back(g);
    if(Glyphs.size() >= 4096) DrawDeferred();
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::IndependNoCopy() {
    // indepent the bitmap, but not to copy the original bitmap
    DropDeferred();
    if(!Bitmap->IsStatic() && Bitmap->IsIndependent())
        return;
    Recreate();
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::Recreate() {
    Recreate(Bitmap->GetWidth(), Bitmap->GetHeight(),
             Bitmap->GetFormat() == TVPTextureFormat::Gray ? 8 : 32);
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::Recreate(tjs_uint w, tjs_uint h, tjs_uint bpp) {
    DropDeferred();
    Bitmap->Release();
    Bitmap = GetRenderManager()->CreateTexture2D(
        nullptr, 0, w, h,
        bpp == 8 ? TVPTextureFormat::Gray : TVPTextureFormat::RGBA);
    FontChanged = true; // informs internal font information is invalidated
}

bool tTVPNativeBaseBitmap::IsIndependent() const {
    if(Covered || !Glyphs.empty())
        DrawDeferred();
    return Bitmap->IsIndependent() && !Bitmap->IsStatic();
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::CompactGPUCache() {
    if(Bitmap) Bitmap->CompactGPUCache();
}
#if 0
//---------------------------------------------------------------------------
tjs_uint tTVPNativeBaseBitmap::GetPalette( tjs_uint index ) const {
	if( !Is8BPP() ) TVPThrowExceptionMessage(TVPInvalidOperationFor32BPP);
	if( index >= Bitmap->GetPaletteCount() )
		TVPThrowExceptionMessage(TJSRangeError);

	return Bitmap->GetPalette()[index];
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::SetPalette( tjs_uint index, tjs_uint color ) {
	if( !Is8BPP() ) TVPThrowExceptionMessage(TVPInvalidOperationFor32BPP);
	if( index >= Bitmap->GetPaletteCount() ) {
		Bitmap->SetPaletteCount( index+1 );
	}
	Bitmap->GetPalette()[index] = color;
}
#endif
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::ApplyFont() {
    // apply font
    if(FontChanged || GlobalFontState != TVPGlobalFontStateMagic) {
        Independ();

        FontChanged = false;
        GlobalFontState = TVPGlobalFontStateMagic;
        CachedText.Clear();
        TextWidth = TextHeight = 0;

        if(PrerenderedFont)
            PrerenderedFont->Release();
        PrerenderedFont = TVPGetPrerenderedMappedFont(Font);

        // compute ascent offset
        GetCurrentRasterizer()->ApplyFont(this, true);
        tjs_int ascent = GetCurrentRasterizer()->GetAscentHeight();
        RadianAngle = Font.Angle * (M_PI / 1800);
        double angle90 = RadianAngle + M_PI_2;
        AscentOfsX = static_cast<tjs_int>(-cos(angle90) * ascent);
        AscentOfsY = static_cast<tjs_int>(sin(angle90) * ascent);

        // compute font hash
        FontHash = tTJSHashFunc<ttstr>::Make(Font.Face);
        FontHash ^= Font.Height ^ Font.Flags ^ Font.Angle;
    } else {
        GetCurrentRasterizer()->ApplyFont(this, false);
    }
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::SetFont(const tTVPFont &font) {
    Font = font;
    FontChanged = true;
}
//---------------------------------------------------------------------------
extern void TVPGetAllFontList(std::vector<ttstr> &list);
void tTVPNativeBaseBitmap::GetFontList(tjs_uint32 flags,
                                       std::vector<ttstr> &list) {
    ApplyFont();
    std::vector<ttstr> ansilist;
    TVPGetAllFontList(ansilist);
    for(std::vector<ttstr>::iterator i = ansilist.begin(); i != ansilist.end();
        i++)
        list.push_back(*i);
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::MapPrerenderedFont(const ttstr &storage) {
    ApplyFont();
    TVPMapPrerenderedFont(Font, storage);
    FontChanged = true;
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::UnmapPrerenderedFont() {
    ApplyFont();
    TVPUnmapPrerenderedFont(Font);
    FontChanged = true;
}
//---------------------------------------------------------------------------
struct tTVPDrawTextData {
    tTVPRect rect;
    tjs_int bmppitch;
    tjs_int opa;
    bool holdalpha;
    tTVPBBBltMethod bltmode;
};


bool tTVPNativeBaseBitmap::InternalBlendText(tTVPCharacterData *data,
                                             tTVPDrawTextData *dtdata,
                                             tjs_uint32 color,
                                             const tTVPRect &srect,
                                             tTVPRect &drect) {
    // blend to the bitmap
    tjs_int pitch = data->Pitch;
    // tjs_uint8 *sl = (tjs_uint8*)GetScanLineForWrite(drect.top);

    iTVPRenderMethod *method = nullptr;
    int opa_id, clr_id;
#define GEMTHOD_OPA_CLR(n)                                                     \
    static iTVPRenderMethod *_method =                                         \
        TVPGetRenderManager()->GetRenderMethod(#n);                            \
    static int _opa_id = _method->EnumParameterID("opacity");                  \
    static int _clr_id = _method->EnumParameterID("color");                    \
    method = _method;                                                          \
    opa_id = _opa_id;                                                          \
    clr_id = _clr_id;

    if(dtdata->bltmode == bmAlphaOnAlpha) {
        if(dtdata->opa > 0) {
            GEMTHOD_OPA_CLR(ApplyColorMap_d);
        } else {
            // opacity removal
            GEMTHOD_OPA_CLR(RemoveOpacity);
        }
    } else if(dtdata->bltmode == bmAlphaOnAddAlpha) {
        GEMTHOD_OPA_CLR(ApplyColorMap_a);
    } else {
        GEMTHOD_OPA_CLR(ApplyColorMap);
    }

    // blend to the texture
    if(!data->Texture) {
        const tjs_int gw = data->BlackBoxX, gh = data->BlackBoxY;
        data->Texture = GetRenderManager()->CreateTexture2D(
            nullptr, pitch, gw, gh, TVPTextureFormat::Gray);
        data->Texture->Update(data->GetData(), TVPTextureFormat::Gray, pitch,
                              tTVPRect(0, 0, gw, gh));
    }

    data->AddRef();
    Glyphs.push_back({ data, method, opa_id, clr_id, dtdata->opa, color, srect,
                       drect, nullptr, static_cast<int>(dtdata->bltmode) });
    if(Glyphs.size() >= 4096 || TVPIsSoftwareRenderManager())
        DrawDeferred();
    return true;
}

bool tTVPNativeBaseBitmap::InternalDrawText(tTVPCharacterData *data, tjs_int x,
                                            tjs_int y, tjs_uint32 color,
                                            tTVPDrawTextData *dtdata,
                                            tTVPRect &drect) {
    // setup destination and source rectangle
    drect.left = x + data->OriginX;
    drect.top = y + data->OriginY;
    drect.right = drect.left + data->BlackBoxX;
    drect.bottom = drect.top + data->BlackBoxY;

    tTVPRect srect;
    srect.left = srect.top = 0;
    srect.right = data->BlackBoxX;
    srect.bottom = data->BlackBoxY;

    // check boundary
    if(drect.left < dtdata->rect.left) {
        srect.left += (dtdata->rect.left - drect.left);
        drect.left = dtdata->rect.left;
    }

    if(drect.right > dtdata->rect.right) {
        srect.right -= (drect.right - dtdata->rect.right);
        drect.right = dtdata->rect.right;
    }

    if(srect.left >= srect.right)
        return false; // not drawable

    if(drect.top < dtdata->rect.top) {
        srect.top += (dtdata->rect.top - drect.top);
        drect.top = dtdata->rect.top;
    }

    if(drect.bottom > dtdata->rect.bottom) {
        srect.bottom -= (drect.bottom - dtdata->rect.bottom);
        drect.bottom = dtdata->rect.bottom;
    }

    if(srect.top >= srect.bottom)
        return false; // not drawable

    return InternalBlendText(data, dtdata, color, srect, drect);
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::DrawGlyph(
    iTJSDispatch2 *glyph, const tTVPRect &destrect, tjs_int x, tjs_int y,
    tjs_uint32 color, tTVPBBBltMethod bltmode, tjs_int opa, bool holdalpha,
    bool aa, tjs_int shlevel, tjs_uint32 shadowcolor, tjs_int shwidth,
    tjs_int shofsx, tjs_int shofsy, tTVPComplexRect *updaterects) {
    if(!Is32BPP())
        TVPThrowExceptionMessage(TVPInvalidOperationFor8BPP);

    if(bltmode == bmAlphaOnAlpha) {
        if(opa < -255)
            opa = -255;
        if(opa > 255)
            opa = 255;
    } else {
        if(opa < 0)
            opa = 0;
        if(opa > 255)
            opa = 255;
    }

    if(opa == 0)
        return; // nothing to do

    tjs_int itemcount;
    tTJSVariant tmp;
    if(TJS_SUCCEEDED(
           glyph->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("count"), 0, &tmp, glyph)))
        itemcount = tmp;
    else
        itemcount = 0;

    if(itemcount < 8)
        TVPThrowExceptionMessage(TVPFaildGlyphForDrawGlyph);

    enum {
        GLYPH_WIDTH,
        GLYPH_HEIGHT,
        GLYPH_ORIGINX,
        GLYPH_ORIGINY,
        GLYPH_INCX,
        GLYPH_INCY,
        GLYPH_INC,
        GLYPH_BITMAP,
        GLYPH_COLORS,
        GLYPH_EOT
    };
    tjs_int glyphitem[7];
    for(tjs_int i = 0; i < 7; i++) {
        if(TJS_FAILED(glyph->PropGetByNum(TJS_MEMBERMUSTEXIST, i, &tmp, glyph)))
            TVPThrowExceptionMessage(TVPFaildGlyphForDrawGlyph);
        glyphitem[i] = tmp;
    }

    if(TJS_FAILED(
           glyph->PropGetByNum(TJS_MEMBERMUSTEXIST, GLYPH_BITMAP, &tmp, glyph)))
        TVPThrowExceptionMessage(TVPFaildGlyphForDrawGlyph);

    tjs_int numcolor = 256;
    if(itemcount >= 9) {
        if(TJS_FAILED(glyph->PropGetByNum(TJS_MEMBERMUSTEXIST, GLYPH_COLORS,
                                          &tmp, glyph)))
            TVPThrowExceptionMessage(TVPFaildGlyphForDrawGlyph);
        numcolor = tmp;
    }
    tTJSVariantOctet *o = tmp.AsOctetNoAddRef();

    Independ();
    ApplyFont();

    tTVPDrawTextData dtdata;
    dtdata.rect = destrect;
    dtdata.bmppitch = GetPitchBytes();
    dtdata.bltmode = bltmode;
    dtdata.opa = opa;
    dtdata.holdalpha = holdalpha;

    tTVPCharacterData *data = nullptr;
    tTVPCharacterData *shadow = nullptr;
    try {
        tGlyphMetrics metrics;
        metrics.CellIncX = glyphitem[GLYPH_INCX];
        metrics.CellIncY = glyphitem[GLYPH_INCY];
        data = new tTVPCharacterData(
            o->GetData(), glyphitem[GLYPH_WIDTH],
            glyphitem[GLYPH_ORIGINX] + AscentOfsX,
            -glyphitem[GLYPH_ORIGINY] + AscentOfsY, glyphitem[GLYPH_WIDTH],
            glyphitem[GLYPH_HEIGHT], metrics, numcolor > 256);

        data->Antialiased = aa;
        data->Blured = false;
        data->BlurWidth = shwidth;
        data->BlurLevel = shlevel;
        data->Gray = numcolor;
        if(shlevel != 0) {
            if(shlevel == 255 && shwidth == 0) {
                // normal shadow
                shadow = data;
                shadow->AddRef();
            } else {
                // blured shadow
                shadow = new tTVPCharacterData(
                    o->GetData(), glyphitem[GLYPH_WIDTH],
                    glyphitem[GLYPH_ORIGINX] + AscentOfsX,
                    -glyphitem[GLYPH_ORIGINY] + AscentOfsY,
                    glyphitem[GLYPH_WIDTH], glyphitem[GLYPH_HEIGHT], metrics,
                    numcolor > 256);
                shadow->Antialiased = aa;
                shadow->Blured = true;
                shadow->BlurWidth = shwidth;
                shadow->BlurLevel = shlevel;
                shadow->Gray = numcolor;
                if(!shadow->FullColored)
                    shadow->Blur();
            }
        }

        if(data) {

            if(data->BlackBoxX != 0 && data->BlackBoxY != 0) {
                tTVPRect drect;
                tTVPRect shadowdrect;

                bool shadowdrawn = false;

                if(shadow) {
                    shadowdrawn =
                        InternalDrawText(shadow, x + shofsx, y + shofsy,
                                         shadowcolor, &dtdata, shadowdrect);
                }

                bool drawn =
                    InternalDrawText(data, x, y, color, &dtdata, drect);
                if(updaterects) {
                    if(!shadowdrawn) {
                        if(drawn)
                            updaterects->Or(drect);
                    } else {
                        if(drawn) {
                            tTVPRect d;
                            TVPUnionRect(&d, drect, shadowdrect);
                            updaterects->Or(d);
                        } else {
                            updaterects->Or(shadowdrect);
                        }
                    }
                }
            }
        }
    } catch(...) {
        if(data)
            data->Release();
        if(shadow)
            shadow->Release();
        throw;
    }

    if(data)
        data->Release();
    if(shadow)
        shadow->Release();
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::DrawTextSingle(
    const tTVPRect &destrect, tjs_int x, tjs_int y, const ttstr &text,
    tjs_uint32 color, tTVPBBBltMethod bltmode, tjs_int opa, bool holdalpha,
    bool aa, tjs_int shlevel, tjs_uint32 shadowcolor, tjs_int shwidth,
    tjs_int shofsx, tjs_int shofsy, tTVPComplexRect *updaterects) {
    // text drawing function for single character

    if(!Is32BPP())
        TVPThrowExceptionMessage(TVPInvalidOperationFor8BPP);

    if(bltmode == bmAlphaOnAlpha) {
        if(opa < -255)
            opa = -255;
        if(opa > 255)
            opa = 255;
    } else {
        if(opa < 0)
            opa = 0;
        if(opa > 255)
            opa = 255;
    }

    if(opa == 0)
        return; // nothing to do

    IndependForText();

    ApplyFont();

    const tjs_char *p = text.c_str();
    tTVPDrawTextData dtdata;
    dtdata.rect = destrect;
    dtdata.bmppitch = GetPitchBytes();
    dtdata.bltmode = bltmode;
    dtdata.opa = opa;
    dtdata.holdalpha = holdalpha;

    tTVPFontAndCharacterData font;
    font.Font = Font;
    font.Antialiased = aa;
    font.Hinting = true;
    font.BlurLevel = shlevel;
    font.BlurWidth = shwidth;
    font.FontHash = FontHash;

    font.Character = *p;

    font.Blured = false;
    tTVPCharacterData *shadow = nullptr;
    tTVPCharacterData *data = nullptr;

    try {
        data = TVPGetCharacter(font, this, PrerenderedFont, AscentOfsX,
                               AscentOfsY);

        if(shlevel != 0) {
            if(shlevel == 255 && shwidth == 0) {
                // normal shadow
                shadow = data;
                shadow->AddRef();
            } else {
                // blured shadow
                font.Blured = true;
                shadow = TVPGetCharacter(font, this, PrerenderedFont,
                                         AscentOfsX, AscentOfsY);
            }
        }

        if(data) {

            if(data->BlackBoxX != 0 && data->BlackBoxY != 0) {
                tTVPRect drect;
                tTVPRect shadowdrect;

                bool shadowdrawn = false;

                if(shadow) {
                    shadowdrawn =
                        InternalDrawText(shadow, x + shofsx, y + shofsy,
                                         shadowcolor, &dtdata, shadowdrect);
                }

                bool drawn =
                    InternalDrawText(data, x, y, color, &dtdata, drect);
                if(updaterects) {
                    if(!shadowdrawn) {
                        if(drawn)
                            updaterects->Or(drect);
                    } else {
                        if(drawn) {
                            tTVPRect d;
                            TVPUnionRect(&d, drect, shadowdrect);
                            updaterects->Or(d);
                        } else {
                            updaterects->Or(shadowdrect);
                        }
                    }
                }
            }
        }
    } catch(...) {
        if(data)
            data->Release();
        if(shadow)
            shadow->Release();
        throw;
    }

    if(data)
        data->Release();
    if(shadow)
        shadow->Release();
}
//---------------------------------------------------------------------------
// structure for holding data for a character
struct tTVPCharacterDrawData {
    tTVPCharacterData *Data; // main character data
    tTVPCharacterData *Shadow; // shadow character data
    tjs_int X, Y;
    tTVPRect ShadowRect;
    bool ShadowDrawn;

    tTVPCharacterDrawData(tTVPCharacterData *data, tTVPCharacterData *shadow,
                          tjs_int x, tjs_int y) {
        Data = data;
        Shadow = shadow;
        X = x;
        Y = y;
        ShadowDrawn = false;

        if(Data)
            Data->AddRef();
        if(Shadow)
            Shadow->AddRef();
    }

    ~tTVPCharacterDrawData() {
        if(Data)
            Data->Release();
        if(Shadow)
            Shadow->Release();
    }

    tTVPCharacterDrawData(const tTVPCharacterDrawData &rhs) {
        Data = Shadow = nullptr;
        *this = rhs;
    }

    void operator=(const tTVPCharacterDrawData &rhs) {
        X = rhs.X;
        Y = rhs.Y;
        ShadowRect = rhs.ShadowRect;
        ShadowDrawn = rhs.ShadowDrawn;

        if(Data != rhs.Data) {
            if(Data)
                Data->Release();
            Data = rhs.Data;
            if(Data)
                Data->AddRef();
        }
        if(Shadow != rhs.Shadow) {
            if(Shadow)
                Shadow->Release();
            Shadow = rhs.Shadow;
            if(Shadow)
                Shadow->AddRef();
        }
    }
};
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::DrawTextMultiple(
    const tTVPRect &destrect, tjs_int x, tjs_int y, const ttstr &text,
    tjs_uint32 color, tTVPBBBltMethod bltmode, tjs_int opa, bool holdalpha,
    bool aa, tjs_int shlevel, tjs_uint32 shadowcolor, tjs_int shwidth,
    tjs_int shofsx, tjs_int shofsy, tTVPComplexRect *updaterects) {
    // text drawing function for multiple characters

    if(!Is32BPP())
        TVPThrowExceptionMessage(TVPInvalidOperationFor8BPP);

    if(bltmode == bmAlphaOnAlpha) {
        if(opa < -255)
            opa = -255;
        if(opa > 255)
            opa = 255;
    } else {
        if(opa < 0)
            opa = 0;
        if(opa > 255)
            opa = 255;
    }

    if(opa == 0)
        return; // nothing to do

    IndependForText();

    ApplyFont();

    const tjs_char *p = text.c_str();
    tTVPDrawTextData dtdata;
    dtdata.rect = destrect;
    dtdata.bmppitch = GetPitchBytes();
    dtdata.bltmode = bltmode;
    dtdata.opa = opa;
    dtdata.holdalpha = holdalpha;

    tTVPFontAndCharacterData font;
    font.Font = Font;
    font.Antialiased = aa;
    font.Hinting = true;
    font.BlurLevel = shlevel;
    font.BlurWidth = shwidth;
    font.FontHash = FontHash;

    std::vector<tTVPCharacterDrawData> drawdata;
    drawdata.reserve(text.GetLen());

    // prepare all drawn characters
    while(*p) // while input string is remaining
    {
        font.Character = *p;

        font.Blured = false;
        tTVPCharacterData *data = nullptr;
        tTVPCharacterData *shadow = nullptr;
        try {
            data = TVPGetCharacter(font, this, PrerenderedFont, AscentOfsX,
                                   AscentOfsY);

            if(data) {
                if(shlevel != 0) {
                    if(shlevel == 255 && shwidth == 0) {
                        // normal shadow
                        // shadow is the same as main character data
                        shadow = data;
                        shadow->AddRef();
                    } else {
                        // blured shadow
                        font.Blured = true;
                        shadow = TVPGetCharacter(font, this, PrerenderedFont,
                                                 AscentOfsX, AscentOfsY);
                    }
                }

                if(data->BlackBoxX != 0 && data->BlackBoxY != 0) {
                    // append to array
                    drawdata.push_back(
                        tTVPCharacterDrawData(data, shadow, x, y));
                }

                // step to the next character position
                x += data->Metrics.CellIncX;
                if(data->Metrics.CellIncY != 0) {
                    // Windows 9x returns negative CellIncY.
                    // so we must verify whether CellIncY is proper.
                    if(Font.Angle < 1800) {
                        if(data->Metrics.CellIncY > 0)
                            data->Metrics.CellIncY = -data->Metrics.CellIncY;
                    } else {
                        if(data->Metrics.CellIncY < 0)
                            data->Metrics.CellIncY = -data->Metrics.CellIncY;
                    }
                    y += data->Metrics.CellIncY;
                }
            }
        } catch(...) {
            if(data)
                data->Release();
            if(shadow)
                shadow->Release();
            throw;
        }
        if(data)
            data->Release();
        if(shadow)
            shadow->Release();

        p++;
    }

    // draw shadows first
    if(shlevel != 0) {
        for(std::vector<tTVPCharacterDrawData>::iterator i = drawdata.begin();
            i != drawdata.end(); i++) {
            tTVPCharacterData *shadow = i->Shadow;

            if(shadow) {
                i->ShadowDrawn =
                    InternalDrawText(shadow, i->X + shofsx, i->Y + shofsy,
                                     shadowcolor, &dtdata, i->ShadowRect);
            }
        }
    }

    // then draw main characters
    // and compute returning update rectangle
    for(std::vector<tTVPCharacterDrawData>::iterator i = drawdata.begin();
        i != drawdata.end(); i++) {
        tTVPCharacterData *data = i->Data;
        tTVPRect drect;

        bool drawn = InternalDrawText(data, i->X, i->Y, color, &dtdata, drect);
        if(updaterects) {
            if(!i->ShadowDrawn) {
                if(drawn)
                    updaterects->Or(drect);
            } else {
                if(drawn) {
                    tTVPRect d;
                    TVPUnionRect(&d, drect, i->ShadowRect);
                    updaterects->Or(d);
                } else {
                    updaterects->Or(i->ShadowRect);
                }
            }
        }
    }
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::GetTextSize(const ttstr &text) {
    ApplyFont();

    if(text != CachedText) {
        CachedText = text;

        if(PrerenderedFont) {
            tjs_uint width = 0;
            const tjs_char *buf = text.c_str();
            while(*buf) {
                const tTVPPrerenderedCharacterItem *item =
                    PrerenderedFont->Find(*buf);
                if(item != nullptr) {
                    width += item->Inc;
                } else {
                    tjs_int w, h;
                    GetCurrentRasterizer()->GetTextExtent(*buf, w, h);
                    width += w;
                }
                buf++;
            }
            TextWidth = width;
            TextHeight = std::abs(Font.Height);
        } else {
            tjs_uint width = 0;
            const tjs_char *buf = text.c_str();

            while(*buf) {
                tjs_int w, h;
                GetCurrentRasterizer()->GetTextExtent(*buf, w, h);
                width += w;
                buf++;
            }
            TextWidth = width;
            TextHeight = std::abs(Font.Height);
        }
    }
}
//---------------------------------------------------------------------------
tjs_int tTVPNativeBaseBitmap::GetTextWidth(const ttstr &text) {
    GetTextSize(text);
    return TextWidth;
}
//---------------------------------------------------------------------------
tjs_int tTVPNativeBaseBitmap::GetTextHeight(const ttstr &text) {
    GetTextSize(text);
    return TextHeight;
}
//---------------------------------------------------------------------------
double tTVPNativeBaseBitmap::GetEscWidthX(const ttstr &text) {
    GetTextSize(text);
    return cos(RadianAngle) * TextWidth;
}
//---------------------------------------------------------------------------
double tTVPNativeBaseBitmap::GetEscWidthY(const ttstr &text) {
    GetTextSize(text);
    return sin(RadianAngle) * (-TextWidth);
}
//---------------------------------------------------------------------------
double tTVPNativeBaseBitmap::GetEscHeightX(const ttstr &text) {
    GetTextSize(text);
    return sin(RadianAngle) * TextHeight;
}
//---------------------------------------------------------------------------
double tTVPNativeBaseBitmap::GetEscHeightY(const ttstr &text) {
    GetTextSize(text);
    return cos(RadianAngle) * TextHeight;
}
//---------------------------------------------------------------------------
void tTVPNativeBaseBitmap::GetFontGlyphDrawRect(const ttstr &text,
                                                struct tTVPRect &area) {
    ApplyFont();
    GetCurrentRasterizer()->GetGlyphDrawRect(text, area);
}
iTVPTexture2D *tTVPNativeBaseBitmap::GetTextureForRender(bool isBlendTarget,
                                                         const tTVPRect *rc) {
    if(isBlendTarget || !rc)
        Independ();
    else {
        int w = Bitmap->GetWidth(), h = Bitmap->GetHeight();
        if(rc->left == 0 && rc->top == 0 && rc->right >= w && rc->bottom >= h) {
            IndependNoCopy();
        } else {
            Independ();
        }
    }
    return GetTexture();
}
//---------------------------------------------------------------------------
