
#ifndef __FREE_TYPE_FONT_RASTERIZER_H__
#define __FREE_TYPE_FONT_RASTERIZER_H__

#include "tjsCommHead.h"
#include "CharacterData.h"
#include "FontRasterizer.h"
#include <vector>

class FreeTypeFontRasterizer : public FontRasterizer {
    tjs_int RefCount;
    class tFreeTypeFace *Face; //!< Faceオブジェクト
    std::vector<class tFreeTypeFace *> FallbackFaces;
    bool FallbackFacesLoaded = false;
    class tTVPNativeBaseBitmap *LastBitmap;
    tTVPFont CurrentFont;
    void ApplyFontStyle(class tFreeTypeFace *face) const;
    void LoadFallbackFaces();
    void ClearFaces();
    //! The face that contains the character; Face when there is none.
    class tFreeTypeFace *SelectFace(tjs_char ch);

public:
    FreeTypeFontRasterizer();
    ~FreeTypeFontRasterizer() override;
    void AddRef() override;
    void Release() override;
    void ApplyFont(class tTVPNativeBaseBitmap *bmp, bool force) override;
    void ApplyFont(const struct tTVPFont &font) override;
    void GetTextExtent(tjs_char ch, tjs_int &w, tjs_int &h) override;
    tjs_int GetAscentHeight() override;
    tTVPCharacterData *GetBitmap(const tTVPFontAndCharacterData &font,
                                 tjs_int aofsx, tjs_int aofsy) override;
    void GetGlyphDrawRect(const ttstr &text, struct tTVPRect &area) override;
};

#endif // __FREE_TYPE_FONT_RASTERIZER_H__
