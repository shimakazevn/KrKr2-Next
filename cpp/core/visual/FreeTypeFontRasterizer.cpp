
#include "FreeTypeFontRasterizer.h"
#include "LayerBitmapIntf.h"
#include "FreeType.h"
#if _WIN32
#include <corecrt_math_defines.h>
#else
#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES
#endif
#include <cmath>
#endif
#include "MsgIntf.h"
#include "FontSystem.h"
#include <complex>

extern void TVPUninitializeFreeFont();
extern FontSystem *TVPFontSystem;
extern std::vector<ttstr> TVPGetFallbackFontNames();

void FreeTypeFontRasterizer::ApplyFontStyle(tFreeTypeFace *face) const {
    face->SetHeight(CurrentFont.Height < 0 ? -CurrentFont.Height
                                           : CurrentFont.Height);
    for(tjs_uint32 flag : { TVP_TF_ITALIC, TVP_TF_BOLD, TVP_TF_UNDERLINE,
                            TVP_TF_STRIKEOUT }) {
        if(CurrentFont.Flags & flag)
            face->SetOption(flag);
        else
            face->ClearOption(flag);
    }
}

void FreeTypeFontRasterizer::LoadFallbackFaces() {
    if(FallbackFacesLoaded)
        return;
    FallbackFacesLoaded = true;
    for(const ttstr &name : TVPGetFallbackFontNames()) {
        try {
            auto *face = new tFreeTypeFace(name, 0);
            ApplyFontStyle(face);
            FallbackFaces.push_back(face);
        } catch(...) {
            // an unusable font is no reason to fail drawing
        }
    }
}

void FreeTypeFontRasterizer::ClearFaces() {
    delete Face;
    Face = nullptr;
    for(auto *face : FallbackFaces)
        delete face;
    FallbackFaces.clear();
    FallbackFacesLoaded = false;
}

static bool isUnicodeSpace(char16_t ch) {
    return (ch >= 0x0009 && ch <= 0x000D) || ch == 0x0020 || ch == 0x0085 ||
        ch == 0x00A0 || ch == 0x1680 || (ch >= 0x2000 && ch <= 0x200A) ||
        ch == 0x2028 || ch == 0x2029 || ch == 0x202F || ch == 0x205F ||
        ch == 0x3000;
}

tFreeTypeFace *FreeTypeFontRasterizer::SelectFace(tjs_char ch) {
    if(!Face || Face->HasCharacter(ch) || (isUnicodeSpace(ch) && ch != 0x3000))
        return Face;
    LoadFallbackFaces();
    for(auto *face : FallbackFaces) {
        if(face->HasCharacter(ch))
            return face;
    }
    return Face;
}

FreeTypeFontRasterizer::FreeTypeFontRasterizer() :
    RefCount(0), Face(nullptr), LastBitmap(nullptr) {
    AddRef();
}
FreeTypeFontRasterizer::~FreeTypeFontRasterizer() {
    ClearFaces();
    TVPUninitializeFreeFont();
}
void FreeTypeFontRasterizer::AddRef() { RefCount++; }
//---------------------------------------------------------------------------
void FreeTypeFontRasterizer::Release() {
    RefCount--;
    LastBitmap = nullptr;
    if(RefCount == 0) {
        ClearFaces();
        delete this;
    }
}
//---------------------------------------------------------------------------
void FreeTypeFontRasterizer::ApplyFont(class tTVPNativeBaseBitmap *bmp,
                                       bool force) {
    if(bmp != LastBitmap || force) {
        ApplyFont(bmp->GetFont());
        LastBitmap = bmp;
    }
}
//---------------------------------------------------------------------------
void FreeTypeFontRasterizer::ApplyFont(const tTVPFont &font) {
    CurrentFont = font;
    ttstr stdname = TVPFontSystem->GetBeingFont(font.Face);
    // TVP_FACE_OPTIONS_NO_ANTIALIASING
    // TVP_FACE_OPTIONS_NO_HINTING
    // TVP_FACE_OPTIONS_FORCE_AUTO_HINTING
    tjs_uint32 opt = 0;
    opt |= (font.Flags & TVP_TF_ITALIC) ? TVP_TF_ITALIC : 0;
    opt |= (font.Flags & TVP_TF_BOLD) ? TVP_TF_BOLD : 0;
    opt |= (font.Flags & TVP_TF_UNDERLINE) ? TVP_TF_UNDERLINE : 0;
    opt |= (font.Flags & TVP_TF_STRIKEOUT) ? TVP_TF_STRIKEOUT : 0;
    opt |= (font.Flags & TVP_TF_FONTFILE) ? TVP_FACE_OPTIONS_FILE : 0;
    if(Face) {
        if(Face->GetFontName() != stdname) {
            delete Face;
            Face = nullptr;
            Face = new tFreeTypeFace(stdname, opt);
        }
    } else {
        Face = new tFreeTypeFace(stdname, opt);
    }
    ApplyFontStyle(Face);
    for(auto *face : FallbackFaces)
        ApplyFontStyle(face);
    LastBitmap = nullptr;
}
//---------------------------------------------------------------------------
void FreeTypeFontRasterizer::GetTextExtent(tjs_char ch, tjs_int &w,
                                           tjs_int &h) {
    if(Face) {
        tGlyphMetrics metrics{};
        if(SelectFace(ch)->GetGlyphSizeFromCharcode(ch, metrics)) {
            w = metrics.CellIncX;
            h = metrics.CellIncY;
        } else {
            w = Face->GetHeight();
            h = w;
        }
    }
}
//---------------------------------------------------------------------------
tjs_int FreeTypeFontRasterizer::GetAscentHeight() {
    if(Face)
        return Face->GetAscent();
    return 0;
}
//---------------------------------------------------------------------------
tTVPCharacterData *
FreeTypeFontRasterizer::GetBitmap(const tTVPFontAndCharacterData &font,
                                  tjs_int aofsx, tjs_int aofsy) {
    if(!Face)
        return nullptr;
    tFreeTypeFace *face = SelectFace(font.Character);
    if(font.Antialiased) {
        face->ClearOption(TVP_FACE_OPTIONS_NO_ANTIALIASING);
    } else {
        face->SetOption(TVP_FACE_OPTIONS_NO_ANTIALIASING);
    }
    if(font.Hinting) {
        face->ClearOption(TVP_FACE_OPTIONS_NO_HINTING);
    } else {
        face->SetOption(TVP_FACE_OPTIONS_NO_HINTING);
    }
    tTVPCharacterData *data = face->GetGlyphFromCharcode(font.Character);
    if(data && face != Face) {
        // keep the base line of the selected font
        data->OriginY += Face->GetAscent() - face->GetAscent();
    }
    if(data == nullptr) {
        data = Face->GetGlyphFromCharcode(0x20); // space
    }
    if(data == nullptr) {
        data = Face->GetGlyphFromCharcode(0x3000); // fullwidth space
    }
    if(data == nullptr) {
        data = new tTVPCharacterData();
        data->Metrics.CellIncX = Face ? Face->GetHeight() / 2 : 16;
        data->Metrics.CellIncY = 0;
        data->BlackBoxX = 0;
        data->BlackBoxY = 0;
    }

    int cx = data->Metrics.CellIncX;
    int cy = data->Metrics.CellIncY;
    if(font.Font.Angle == 0) {
        data->Metrics.CellIncX = cx;
        data->Metrics.CellIncY = 0;
    } else if(font.Font.Angle == 2700) {
        data->Metrics.CellIncX = 0;
        data->Metrics.CellIncY = cx;
    } else {
        double angle = font.Font.Angle * (M_PI / 1800);
        data->Metrics.CellIncX = static_cast<tjs_int>(std::cos(angle) * cx);
        data->Metrics.CellIncY = static_cast<tjs_int>(-std::sin(angle) * cx);
    }

    data->Antialiased = font.Antialiased;
    data->FullColored = false;
    data->Blured = font.Blured;
    data->BlurWidth = font.BlurWidth;
    data->BlurLevel = font.BlurLevel;
    data->OriginX += aofsx; // for vertical text
                            //	data->OriginY += aofsy;

    // apply blur
    if(font.Blured)
        data->Blur(); // nasty ...
    return data;
}
//---------------------------------------------------------------------------
void FreeTypeFontRasterizer::GetGlyphDrawRect(const ttstr &text,
                                              tTVPRect &area) {
    if(!Face) {
        area.left = area.top = area.right = area.bottom = 0;
        return;
    }
    area.left = area.top = area.right = area.bottom = 0;
    tjs_int offsetx = 0;
    tjs_int offsety = 0;
    tjs_uint len = text.length();
    for(tjs_uint i = 0; i < len; i++) {
        tjs_char ch = text[i];
        tjs_int ax, ay;
        tTVPRect rt(0, 0, 0, 0);
        tFreeTypeFace *face = SelectFace(ch);
        face->ClearOption(TVP_FACE_OPTIONS_NO_ANTIALIASING);
        face->ClearOption(TVP_FACE_OPTIONS_NO_HINTING);
        bool result = face->GetGlyphRectFromCharcode(rt, ch, ax, ay);
        if(result && face != Face)
            rt.add_offsets(0, Face->GetAscent() - face->GetAscent());
        if(result == false)
            result = Face->GetGlyphRectFromCharcode(rt, Face->GetDefaultChar(),
                                                    ax, ay);
        if(result == false)
            result = Face->GetGlyphRectFromCharcode(rt, Face->GetFirstChar(),
                                                    ax, ay);
        if(result == false) {
            ax = Face ? Face->GetHeight() / 2 : 16;
            ay = 0;
            result = true;
        }
        if(result) {
            rt.add_offsets(offsetx, offsety);
            if(i != 0) {
                area.do_union(rt);
            } else {
                area = rt;
            }
        }
        offsetx += ax;
        offsety = 0;
    }
}
