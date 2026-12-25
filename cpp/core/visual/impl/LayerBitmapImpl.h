//---------------------------------------------------------------------------
/*
        TVP2 ( T Visual Presenter 2 )  A script authoring tool
        Copyright (C) 2000 W.Dee <dee@kikyou.info> and contributors

        See details of license at "license.txt"
*/
//---------------------------------------------------------------------------
// Base Layer Bitmap implementation
//---------------------------------------------------------------------------
#ifndef LayerBitmapImplH
#define LayerBitmapImplH

#include "tvpfontstruc.h"
#include "ComplexRect.h"

#include "BitmapInfomation.h"

//---------------------------------------------------------------------------
extern void TVPSetFontCacheForLowMem();
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTVPBitmap : internal bitmap object
//---------------------------------------------------------------------------
class tTVPBitmap {
public:
    static const tjs_int DEFAULT_PALETTE_COUNT = 256;

private:
    tjs_int RefCount;

    void *Bits; // pointer to bitmap bits
    BitmapInfomation *BitmapInfo; // DIB information

    tjs_int PitchBytes; // bytes required in a line
    tjs_int PitchStep; // step bytes to next(below) line
    tjs_int Width; // actual width
    tjs_int Height; // actual height

    tjs_int ActualPalCount;
    tjs_uint *Palette;

public:
    tTVPBitmap(tjs_uint width, tjs_uint height, tjs_uint bpp);
    // for async load
    // @param bits :
    // tTVPBitmapBitsAlloc::Allocで確保したものを使用すること
    tTVPBitmap(tjs_uint width, tjs_uint height, tjs_uint bpp, void *bits);

    tTVPBitmap(const tTVPBitmap &r);

    ~tTVPBitmap();

    void Allocate(tjs_uint width, tjs_uint height, tjs_uint bpp);

    void AddRef() { RefCount++; }

    void Release() {
        if(RefCount == 1)
            delete this;
        else
            RefCount--;
    }

    [[nodiscard]] tjs_uint GetWidth() const { return Width; }
    [[nodiscard]] tjs_uint GetHeight() const { return Height; }

    [[nodiscard]] tjs_uint GetBPP() const { return BitmapInfo->GetBPP(); }
    [[nodiscard]] bool Is32bit() const { return BitmapInfo->Is32bit(); }
    [[nodiscard]] bool Is8bit() const { return BitmapInfo->Is8bit(); }

    [[nodiscard]] void *GetScanLine(tjs_uint l) const;

    [[nodiscard]] tjs_int GetPitch() const { return PitchStep; }

    [[nodiscard]] bool IsIndependent() const { return RefCount == 1; }

    [[nodiscard]] const BitmapInfomation *GetBitmapInfomation() const {
        return BitmapInfo;
    }
#ifdef _WIN32
    const TVPBITMAPINFO *GetBITMAPINFO() const {
        return BitmapInfo->GetBITMAPINFO();
    }
    const TVPBITMAPINFOHEADER *GetBITMAPINFOHEADER() const {
        return (const TVPBITMAPINFOHEADER *)(BitmapInfo->GetBITMAPINFO());
    }
#endif

    [[nodiscard]] const void *GetBits() const { return Bits; }
    [[nodiscard]] const tjs_uint *GetPalette() const { return Palette; };
    tjs_uint *GetPalette() { return Palette; };
    [[nodiscard]] tjs_uint GetPaletteCount() const { return ActualPalCount; };
    void SetPaletteCount(tjs_uint count);

    bool IsOpaque = false;
};
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTVPNativeBaseBitmap
//---------------------------------------------------------------------------
class iTVPTexture2D;
class tTVPComplexRect;
class tTVPCharacterData;
struct tTVPDrawTextData;
class tTVPPrerenderedFont;
class tTVPNativeBaseBitmap {
public:
    tTVPNativeBaseBitmap(/*tjs_uint w, tjs_uint h, tjs_uint bpp*/);
    tTVPNativeBaseBitmap(const tTVPNativeBaseBitmap &r);
    virtual ~tTVPNativeBaseBitmap();

    /* metrics */
    [[nodiscard]] tjs_uint GetWidth() const;
    void SetWidth(tjs_uint w);
    [[nodiscard]] tjs_uint GetHeight() const;
    void SetHeight(tjs_uint h);

    void SetSize(tjs_uint w, tjs_uint h, bool keepimage = true);
    // for async load
    // @param bits :
    // tTVPBitmapBitsAlloc::Allocで確保したものを使用すること
    void SetSizeAndImageBuffer(tTVPBitmap *bmp);

    /* color depth */
    [[nodiscard]] tjs_uint GetBPP() const;

    [[nodiscard]] bool Is32BPP() const;
    [[nodiscard]] bool Is8BPP() const;
    [[nodiscard]] bool IsOpaque() const;

    /* assign */
    bool Assign(const tTVPNativeBaseBitmap &rhs);
    bool AssignBitmap(const tTVPNativeBaseBitmap &rhs); // assigns only bitmap
    bool AssignTexture(iTVPTexture2D *tex);

    /* scan line */
    [[nodiscard]] const void *GetScanLine(tjs_uint l) const;
    void *GetScanLineForWrite(tjs_uint l);
    [[nodiscard]] tjs_int GetPitchBytes() const;

    /* object lifetime management */
    void Independ();
    void IndependNoCopy();
    void Recreate();
    void Recreate(tjs_uint w, tjs_uint h, tjs_uint bpp);

    [[nodiscard]] bool IsIndependent() const;

    /* other utilities */
    [[nodiscard]] iTVPTexture2D *GetTexture() const {
        if(Covered || !Glyphs.empty())
            DrawDeferred();
        return Bitmap;
    }
    virtual iTVPTexture2D *GetTextureForRender(bool isBlendTarget,
                                               const tTVPRect *rc);
    void CompactGPUCache();
#if 0
	tjs_uint GetPalette( tjs_uint index ) const;
	void SetPalette( tjs_uint index, tjs_uint color );
#endif
    /* font and text functions */
private:
    tTVPFont Font;
    bool FontChanged;
    tjs_int GlobalFontState;

    // v--- these can be recreated in ApplyFont if FontChanged flag is
    // set
    tTVPPrerenderedFont *PrerenderedFont;
    tjs_int AscentOfsX;
    tjs_int AscentOfsY;
    double RadianAngle;
    tjs_uint32 FontHash;
    // ^---

    void ApplyFont();

public:
    void SetFont(const tTVPFont &font);
    [[nodiscard]] const tTVPFont &GetFont() const { return Font; };

    void GetFontList(tjs_uint32 flags, std::vector<ttstr> &list);

    void MapPrerenderedFont(const ttstr &storage);
    void UnmapPrerenderedFont();

private:
    bool InternalBlendText(tTVPCharacterData *data, tTVPDrawTextData *dtdata,
                           tjs_uint32 color, const tTVPRect &srect,
                           tTVPRect &drect);

    bool InternalDrawText(tTVPCharacterData *data, tjs_int x, tjs_int y,
                          tjs_uint32 shadowcolor, tTVPDrawTextData *dtdata,
                          tTVPRect &drect);

public:
    void DrawTextSingle(const tTVPRect &destrect, tjs_int x, tjs_int y,
                        const ttstr &text, tjs_uint32 color,
                        tTVPBBBltMethod bltmode, tjs_int opa = 255,
                        bool holdalpha = true, bool aa = true,
                        tjs_int shlevel = 0, tjs_uint32 shadowcolor = 0,
                        tjs_int shwidth = 0, tjs_int shofsx = 0,
                        tjs_int shofsy = 0,
                        tTVPComplexRect *updaterects = nullptr);
    void DrawTextMultiple(const tTVPRect &destrect, tjs_int x, tjs_int y,
                          const ttstr &text, tjs_uint32 color,
                          tTVPBBBltMethod bltmode, tjs_int opa = 255,
                          bool holdalpha = true, bool aa = true,
                          tjs_int shlevel = 0, tjs_uint32 shadowcolor = 0,
                          tjs_int shwidth = 0, tjs_int shofsx = 0,
                          tjs_int shofsy = 0,
                          tTVPComplexRect *updaterects = nullptr);
    void DrawText(const tTVPRect &destrect, tjs_int x, tjs_int y,
                  const ttstr &text, tjs_uint32 color, tTVPBBBltMethod bltmode,
                  tjs_int opa = 255, bool holdalpha = true, bool aa = true,
                  tjs_int shlevel = 0, tjs_uint32 shadowcolor = 0,
                  tjs_int shwidth = 0, tjs_int shofsx = 0, tjs_int shofsy = 0,
                  tTVPComplexRect *updaterects = nullptr) {
        tjs_int len = text.GetLen();
        if(len == 0)
            return;
        if(len >= 2)
            DrawTextMultiple(destrect, x, y, text, color, bltmode, opa,
                             holdalpha, aa, shlevel, shadowcolor, shwidth,
                             shofsx, shofsy, updaterects);
        else /* if len == 1 */
            DrawTextSingle(destrect, x, y, text, color, bltmode, opa, holdalpha,
                           aa, shlevel, shadowcolor, shwidth, shofsx, shofsy,
                           updaterects);
    }
    void DrawGlyph(iTJSDispatch2 *glyph, const tTVPRect &destrect, tjs_int x,
                   tjs_int y, tjs_uint32 color, tTVPBBBltMethod bltmode,
                   tjs_int opa = 255, bool holdalpha = true, bool aa = true,
                   tjs_int shlevel = 0, tjs_uint32 shadowcolor = 0,
                   tjs_int shwidth = 0, tjs_int shofsx = 0, tjs_int shofsy = 0,
                   tTVPComplexRect *updaterects = nullptr);

private:
    tjs_int TextWidth;
    tjs_int TextHeight;
    ttstr CachedText;

    void GetTextSize(const ttstr &text);

public:
    tjs_int GetTextWidth(const ttstr &text);
    tjs_int GetTextHeight(const ttstr &text);
    double GetEscWidthX(const ttstr &text);
    double GetEscWidthY(const ttstr &text);
    double GetEscHeightX(const ttstr &text);
    double GetEscHeightY(const ttstr &text);
    void GetFontGlyphDrawRect(const ttstr &text, struct tTVPRect &area);

protected:
    // tTVPBitmap *Bitmap;
    iTVPTexture2D *Bitmap;

    // A picture that covers this whole bitmap and is not drawn into Bitmap
    // yet. Games move full screen pictures with one affineCopy per frame, and
    // composing them needs only the original. As long as Covered is set,
    // Bitmap holds nothing valid; everybody who needs it goes through
    // GetTexture(), which draws the picture first.
    struct tCover {
        iTVPTexture2D *Texture = nullptr; // referenced while Covered
        tTVPRect Rect; // source area
        tTVPPointD Points[3]; // where its corners go: LT, RT, LB
        // Only the colors are replaced, Bitmap still holds the alpha channel.
        bool KeepAlpha = false;
    };
    mutable bool Covered = false;
    mutable tCover Cover;

    void SetCover(iTVPTexture2D *tex, const tTVPRect &rect,
                  const tTVPPointD *points, bool keepalpha = false);

    // Characters drawn to this bitmap that are not in Bitmap yet. Message
    // windows draw every character to the front and the back page in turn, and
    // changing the render target for each one is slow on phones.
    struct tGlyphDraw {
        class tTVPCharacterData *Data; // referenced
        class iTVPRenderMethod *Method;
        int OpaId, ColorId;
        tjs_int Opa;
        tjs_uint32 Color;
        tTVPRect Src, Dest;
        // A small picture instead of a character, when Picture is set: message windows that let each character fade in lay them one by one on two
        // bitmaps in turn. Referenced, so that whoever changes it gets a copy.
        iTVPTexture2D *Picture = nullptr;
        int Blend = 0; // tTVPBBBltMethod, with Opa; of a character, too
        bool HoldAlpha = false;
    };
    mutable std::vector<tGlyphDraw> Glyphs;
    // Nothing but a few characters that wait, on an empty bitmap with alpha. Such a one can be handed on, and laid on another one, without ever being drawn by itself.
    bool OnlyCharacters() const;
    // Those of a bitmap that has nothing else, as if its part src were laid at dest over what is here
    void TakeCharacters(const tTVPNativeBaseBitmap &from, const tTVPRect &src, const tTVPRect &dest);
    void PutOff(iTVPTexture2D *picture, const tTVPRect &src, const tTVPRect &dest, int blend, tjs_int opa, bool holdalpha);

    // Covered and Glyphs are never set both.
    // forgets what is not drawn yet; false if there was nothing
    bool DropDeferred() const;
    void DrawDeferred() const;
    void IndependForText();

public:
    void operator=(const tTVPNativeBaseBitmap &rhs) { Assign(rhs); }
    virtual class iTVPRenderManager *GetRenderManager() = 0;
};
//---------------------------------------------------------------------------

#endif
