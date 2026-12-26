#include "FontImpl.h"
#include <ft2build.h>
#include FT_TRUETYPE_IDS_H
#include FT_SFNT_NAMES_H
#include FT_FREETYPE_H
#include "StorageIntf.h"
#include "DebugIntf.h"
#include "MsgIntf.h"
#include <map>
#include <cmath>
#include "Application.h"
#include "Platform.h"
#include "ConfigManager/IndividualConfigManager.h"
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

extern bool TVPEncodeUTF8ToUTF16(ttstr &output, const std::string &source);

#include <fstream>
#include <vector>
#include "StorageImpl.h"
#include "BinaryStream.h"
#include <spdlog/spdlog.h>
#ifdef __APPLE__
#include <TargetConditionals.h>
#if TARGET_OS_IOS
#include <CoreText/CoreText.h>
#include <CoreFoundation/CoreFoundation.h>
#endif
#endif

#if defined(KRKR_SWITCH)
#include <switch.h>
#endif

tTJSHashTable<ttstr, TVPFontNamePathInfo, tTVPttstrHash> TVPFontNames;
static ttstr TVPDefaultFontName;
const ttstr &TVPGetDefaultFontName() { return TVPDefaultFontName; }

// Always refers to the font of the system. The default font may be replaced by a
// font of the game that only contains a part of the characters.
static const tjs_char *const TVPSystemFallbackFontName =
    TJS_W("*system fallback*");
std::vector<ttstr> TVPGetFallbackFontNames() {
    TVPInitFontNames();
    std::vector<ttstr> names;
    for(const tjs_char *name :
        { TVPDefaultFontName.c_str(), TVPSystemFallbackFontName,
          TJS_W("MotoyaLCedar"), TJS_W("Source Han Sans JP") }) {
        if(name && *name && TVPFontNames.Find(name))
            names.emplace_back(name);
    }
    return names;
}
void TVPGetAllFontList(std::vector<ttstr> &list) {
    auto itend = TVPFontNames.GetLast();
    for(auto it = TVPFontNames.GetFirst(); it != itend; ++it) {
        list.push_back(it.GetKey());
    }
}

static FT_Library TVPFontLibrary;

const FT_Library TVPGetFontLibrary() {

    if(!TVPFontLibrary) {
        FT_Error error = FT_Init_FreeType(&TVPFontLibrary);
        if(error)
            TVPThrowExceptionMessage(
                (ttstr(TJS_W("Initialize FreeType failed, error = ")) +
                 TJSIntegerToString((tjs_int)error))
                    .c_str());
        TVPInitFontNames();
    }
    return TVPFontLibrary;
}

void TVPReleaseFontLibrary() {
    if(TVPFontLibrary) {
        FT_Done_FreeType(TVPFontLibrary);
    }
}
//---------------------------------------------------------------------------
static int TVPInternalEnumFonts(
    FT_Byte *pBuf, int buflen, const ttstr &FontPath,
    const std::function<tTJSBinaryStream *(TVPFontNamePathInfo *)> &getter) {
    unsigned int faceCount = 0;
    FT_Face fontface;
    FT_Error error =
        FT_New_Memory_Face(TVPGetFontLibrary(), pBuf, buflen, 0, &fontface);
    if(error) {
        TVPAddLog(ttstr(TJS_W("Load Font \"") + FontPath + "\" failed (" +
                        TJSIntegerToString((int)error) + ")"));
        return faceCount;
    }
    int nFaceNum = fontface->num_faces;
    for(int i = 0; i < nFaceNum; ++i) {
        if(i > 0) {
            if(FT_New_Memory_Face(TVPGetFontLibrary(), pBuf, buflen, i,
                                  &fontface)) {
                continue;
            }
        }
        if(FT_IS_SCALABLE(fontface)) {
            FT_UInt namecount = FT_Get_Sfnt_Name_Count(fontface);
            int addCount = 0;
            for(FT_UInt j = 0; j < namecount; ++j) {
                FT_SfntName name;
                if(FT_Get_Sfnt_Name(fontface, j, &name)) {
                    continue;
                }
                if(name.name_id != TT_NAME_ID_FONT_FAMILY) {
                    continue;
                }
                if(name.platform_id != TT_PLATFORM_MICROSOFT) {
                    continue;
                }
                switch(name.language_id) { // for CJK names
                    case TT_MS_LANGID_JAPANESE_JAPAN:
                    case TT_MS_LANGID_CHINESE_GENERAL:
                    case TT_MS_LANGID_CHINESE_TAIWAN:
                    case TT_MS_LANGID_CHINESE_PRC:
                    case TT_MS_LANGID_CHINESE_HONG_KONG:
                    case TT_MS_LANGID_CHINESE_SINGAPORE:
                    case TT_MS_LANGID_KOREAN_EXTENDED_WANSUNG_KOREA:
                    case TT_MS_LANGID_KOREAN_JOHAB_KOREA:
                        break;
                    default:
                        continue;
                }
                ttstr fontname;
                if(name.encoding_id == TT_MS_ID_UNICODE_CS) {
                    std::vector<tjs_char> tmp;
                    int namelen = name.string_len / 2;
                    tmp.resize(namelen + 1);
                    for(int k = 0; k < namelen; ++k) {
                        tmp[k] = (name.string[k * 2] << 8) |
                            (name.string[k * 2 + 1]);
                    }
                    fontname = &tmp.front();
                } else {
                    continue;
                }
                TVPFontNamePathInfo info;
                info.Path = FontPath;
                info.Index = j;
                info.Getter = getter;
                TVPFontNames.Add(fontname, info);
                addCount = 1;
            }
            /*if (!addCount)*/ {
                ttstr fontname;
                if(fontface->family_name) {
                    TVPEncodeUTF8ToUTF16(fontname, std::string(fontface->family_name));
                }
                if(fontname.IsEmpty()) {
                    fontname = ttstr((tjs_nchar *)fontface->family_name); // fallback
                }
                TVPFontNamePathInfo info;
                info.Path = FontPath;
                info.Index = i;
                info.Getter = getter;
                TVPFontNames.Add(fontname, info);

                if(TVPDefaultFontName.IsEmpty() && !fontname.IsEmpty()) {
                    TVPDefaultFontName = fontname;
                }

                if(fontface->style_name) {
                    ttstr stylename;
                    TVPEncodeUTF8ToUTF16(stylename, std::string(fontface->style_name));
                    if(!stylename.IsEmpty()) {
                        ttstr fullname = fontname + TJS_W(" ") + stylename;
                        TVPFontNames.Add(fullname, info);
                        if(fullname.IndexOf(TJS_W("Medium")) >= 0 || fullname.IndexOf(TJS_W("Signika")) >= 0) {
                            TVPDefaultFontName = fullname;
                        }
                    }
                }

                TVPFontNames.Add(TJS_W("user"), info);
                TVPFontNames.Add(TJS_W("default"), info);
                TVPFontNames.Add(TJS_W("system"), info);
            }
            ++faceCount;
        }

        FT_Done_Face(fontface);
    }
    return faceCount;
}

/**
 *  only support little word!!!
 * @param FontPath font path str
 * @return load failed return 0, otherwise > 0
 */
int TVPEnumFontsProc(const ttstr &FontPath) {
    if(!TVPIsExistentStorageNoSearch(FontPath)) {
        return 0;
    }

    tTJSBinaryStream *Stream = TVPCreateStream(FontPath, TJS_BS_READ);
    if(!Stream) {
        return 0;
    }
    int bufflen = Stream->GetSize();
    std::vector<FT_Byte> buf;
    buf.resize(bufflen);
    Stream->ReadBuffer(&buf.front(), bufflen);
    delete Stream;
    return TVPInternalEnumFonts(&buf.front(), bufflen, FontPath, nullptr);
}

tTJSBinaryStream *TVPCreateFontStream(const ttstr &fontname) {
    TVPFontNamePathInfo *info = TVPFindFont(fontname);
    if(!info) {
        info = TVPFontNames.Find(TVPDefaultFontName);
        if(!info)
            return nullptr;
    }
    if(info->Getter) {
        return info->Getter(info);
    }
    return TVPCreateBinaryStreamForRead(info->Path, TJS_W(""));
}

//---------------------------------------------------------------------------
#ifdef __ANDROID__
extern std::vector<ttstr> Android_GetExternalStoragePath();
extern ttstr Android_GetInternalStoragePath();
extern ttstr Android_GetApkStoragePath();
#endif
void TVPInitFontNames() {
    static bool TVPFontNamesInit = false;
    // enumlate all fonts
    if(TVPFontNamesInit)
        return;
    TVPFontNamesInit = true;
#ifdef __ANDROID__
    std::vector<ttstr> pathlist = Android_GetExternalStoragePath();
#endif
    do {
        ttstr userFont =
            IndividualConfigManager::GetInstance()->GetValue<std::string>(
                "default_font", "");
        if(!userFont.IsEmpty() && TVPEnumFontsProc(userFont))
            break;

        if(TVPEnumFontsProc(TVPGetAppPath() + "default.ttf"))
            break;
        if(TVPEnumFontsProc(TVPGetAppPath() + "default.ttc"))
            break;
        if(TVPEnumFontsProc(TVPGetAppPath() + "default.otf"))
            break;
        if(TVPEnumFontsProc(TVPGetAppPath() + "default.otc"))
            break;
#if defined(__ANDROID__)
        int fontCount = 0;
        for(const ttstr &path : pathlist) {
            fontCount += TVPEnumFontsProc(path + "/default.ttf");
            if(fontCount)
                break;
        }
        if(fontCount)
            break;

        if(TVPEnumFontsProc(Android_GetInternalStoragePath() + "/default.ttf"))
            break;

#elif defined(WIN32)
        if(TVPEnumFontsProc(TJS_W("file://./c/Windows/Fonts/msyh.ttf")))
            break;
        if(TVPEnumFontsProc(TJS_W("file://./c/Windows/Fonts/simhei.ttf")))
            break;
#elif defined(__APPLE__)
#if TARGET_OS_IOS
        // iOS: system fonts cannot be accessed via the engine's file://
        // storage system due to sandbox and path-normalization (lowercase).
        // Use direct POSIX reads via tryReadFont below instead.
        // (falls through to the "internal storage" block)
#else
        // macOS: system fonts are accessible via the engine's storage layer
        if(TVPEnumFontsProc(TJS_W("file://./System/Library/Fonts/PingFang.ttc")))
            break;
        if(TVPEnumFontsProc(
               TJS_W("file://./System/Library/Fonts/Hiragino Sans GB.ttc")))
            break;
        if(TVPEnumFontsProc(
               TJS_W("file://./System/Library/Fonts/Supplemental/Arial Unicode.ttf")))
            break;
#endif
#endif

        { // from internal storage (or system fonts on iOS)
            // Read font file using standard file I/O
            auto tryReadFont = [](const std::string &path) -> std::vector<uint8_t> {
                std::ifstream ifs(path, std::ios::binary | std::ios::ate);
                if (!ifs.is_open()) return {};
                auto size = ifs.tellg();
                if (size <= 0) return {};
                std::vector<uint8_t> data(static_cast<size_t>(size));
                ifs.seekg(0);
                ifs.read(reinterpret_cast<char*>(data.data()), size);
                return data;
            };

            // Helper: load a font from POSIX path and register it.
            auto tryLoadFontDirect = [&tryReadFont](const std::string &path,
                                                     const std::string &label) -> bool {
                auto fdata = tryReadFont(path);
                if (fdata.empty()) return false;
                spdlog::info("loaded system font: {}", path);
                return TVPInternalEnumFonts(
                    fdata.data(), fdata.size(), label.c_str(),
                    [&tryReadFont](TVPFontNamePathInfo *info) -> tTJSBinaryStream * {
                        auto d = tryReadFont(info->Path.AsStdString());
                        if (d.empty()) return nullptr;
                        auto *ret = new tTVPMemoryStream();
                        ret->WriteBuffer(d.data(), d.size());
                        ret->SetPosition(0);
                        return ret;
                    }) > 0;
            };

#if defined(__ANDROID__)
            if(tryLoadFontDirect("/system/fonts/NotoSansCJK-Regular.ttc",
                                 "/system/fonts/NotoSansCJK-Regular.ttc"))
                break;
            if(tryLoadFontDirect("/system/fonts/NotoSansSC-Regular.otf",
                                 "/system/fonts/NotoSansSC-Regular.otf"))
                break;
            if(tryLoadFontDirect("/system/fonts/DroidSansFallback.ttf",
                                 "/system/fonts/DroidSansFallback.ttf"))
                break;
#endif

#if defined(KRKR_SWITCH)
            // The font of the console, which stays in memory that all programs share. Japanese and Latin; letters that it does not
            // have come from the fonts of the game.
            static PlFontData shared{};
            if(!shared.address && R_SUCCEEDED(plInitialize(PlServiceType_User)))
                plGetSharedFontByType(&shared, PlSharedFontType_Standard);
            if(shared.address &&
               TVPInternalEnumFonts(static_cast<FT_Byte *>(shared.address), static_cast<int>(shared.size), "switch shared font",
                                    [](TVPFontNamePathInfo *) -> tTJSBinaryStream * {
                                        auto *ret = new tTVPMemoryStream();
                                        ret->WriteBuffer(shared.address, shared.size);
                                        ret->SetPosition(0);
                                        return ret;
                                    }) > 0) {
                spdlog::info("using the shared font of the console, {} bytes", shared.size);
                break;
            }
#endif

#if defined(__linux__) && !defined(__ANDROID__)
            // Where the desktops of Linux put a font with Japanese letters; else one that has Latin ones at least.
            bool found = false;
            for(const char *file : { "opentype/noto/NotoSansCJK-Regular.ttc", "noto-cjk/NotoSansCJK-Regular.ttc", "google-noto-cjk/NotoSansCJK-Regular.ttc",
                                     "google-noto-sans-cjk-fonts/NotoSansCJK-Regular.ttc", "truetype/fonts-japanese-gothic.ttf", "opentype/ipafont-gothic/ipag.ttf",
                                     "truetype/noto/NotoSans-Regular.ttf", "noto/NotoSans-Regular.ttf", "truetype/dejavu/DejaVuSans.ttf", "TTF/DejaVuSans.ttf",
                                     "dejavu-sans-fonts/DejaVuSans.ttf" }) {
                const std::string path = std::string("/usr/share/fonts/") + file;
                if((found = tryLoadFontDirect(path, path)))
                    break;
            }
            if(found)
                break;
#endif

#if defined(__APPLE__) && TARGET_OS_IOS
            // iOS: use CoreText API to get system font data (sandbox-safe).
            {
                // Preferred font names in order: Hiragino Sans (JP), PingFang SC (CN)
                static const char *preferredFonts[] = {
                    "HiraginoSans-W3",
                    "PingFangSC-Regular",
                    "HiraMinProN-W3",
                    nullptr
                };
                bool loaded = false;
                for (const char **fname = preferredFonts; *fname && !loaded; ++fname) {
                    CFStringRef fontName = CFStringCreateWithCString(
                        kCFAllocatorDefault, *fname, kCFStringEncodingUTF8);
                    if (!fontName) continue;

                    CTFontRef ctFont = CTFontCreateWithName(fontName, 12.0, nullptr);
                    CFRelease(fontName);
                    if (!ctFont) continue;

                    // Get the font URL from the CTFont descriptor
                    CTFontDescriptorRef desc = CTFontCopyFontDescriptor(ctFont);
                    CFURLRef fontURL = desc
                        ? (CFURLRef)CTFontDescriptorCopyAttribute(desc, kCTFontURLAttribute)
                        : nullptr;

                    if (fontURL) {
                        char pathBuf[1024];
                        if (CFURLGetFileSystemRepresentation(fontURL, true,
                                (UInt8 *)pathBuf, sizeof(pathBuf))) {
                            std::string fontPath(pathBuf);
                            spdlog::info("iOS CoreText font path: {}", fontPath);
                            if (tryLoadFontDirect(fontPath, fontPath)) {
                                loaded = true;
                            }
                        }
                        CFRelease(fontURL);
                    }
                    if (desc) CFRelease(desc);
                    CFRelease(ctFont);
                }
                if (loaded) break;
            }
#endif

            auto data = tryReadFont("NotoSansCJK-Regular.ttc");
            if (data.empty()) {
                data = tryReadFont("fonts/NotoSansCJK-Regular.ttc");
            }
            if (data.empty()) {
                spdlog::warn("internal font file not found: NotoSansCJK-Regular.ttc");
            } else if(TVPInternalEnumFonts(
                   data.data(), data.size(), "NotoSansCJK-Regular.ttc",
                   [&tryReadFont](TVPFontNamePathInfo *info) -> tTJSBinaryStream * {
                       auto fdata = tryReadFont(info->Path.AsStdString());
                       if (fdata.empty()) return nullptr;
                       auto *ret = new tTVPMemoryStream();
                       ret->WriteBuffer(fdata.data(), fdata.size());
                       ret->SetPosition(0);
                       return ret;
                   }))
                break;
        }
    } while(false);
    if(TVPFontNames.GetCount() > 0) {
        // set default fontface name
        TVPDefaultFontName = TVPFontNames.GetLast().GetKey();
        if(const TVPFontNamePathInfo *system = TVPFontNames.Find(TJS_W("system"))) {
            const TVPFontNamePathInfo info = *system;
            TVPFontNames.Add(TVPSystemFallbackFontName, info);
        }
    }

    // check exePath + "/fonts/*.ttf"
    {
        std::vector<ttstr> list;
        auto lister = [&](const ttstr &name, tTVPLocalFileInfo *s) {
            if(s->Mode & (S_IFREG | S_IFDIR)) {
                list.emplace_back(name);
            }
        };
#ifdef __ANDROID__
        TVPGetLocalFileListAt(Android_GetInternalStoragePath() + "/fonts",
                              lister);
        for(const ttstr &path : pathlist) {
            TVPGetLocalFileListAt(path + "/fonts", lister);
        }
#endif
        TVPGetLocalFileListAt(TVPGetAppPath() + "/fonts", lister);
        auto itend = list.end();
        for(auto it = list.begin(); it != itend; ++it) {
            TVPEnumFontsProc(*it);
        }
    }

    if(TVPDefaultFontName.IsEmpty()) {
        TVPShowSimpleMessageBox(
            ("Could not found any font.\nPlease ensure that at "
             "least \"default.ttf\" exists"),
            "Exception Occured");
    }
}
//---------------------------------------------------------------------------
//---------------------------------------------------------------------------
TVPFontNamePathInfo *TVPFindFont(const ttstr &fontname) {
    // Scan game storage fonts if archives were mounted after startup
    static bool gameFontsScanned = false;
    if(!gameFontsScanned) {
        static const tjs_char *game_fonts[] = {
            TJS_W("SignikaNegative-Medium.ttf"),
            TJS_W("SignikaNegative-Regular.ttf"),
            TJS_W("SignikaNegative-SemiBold.ttf"),
            TJS_W("SignikaNegative-Bold.ttf"),
            TJS_W("SignikaNegative-Light.ttf"),
            TJS_W("MTLc3m.ttf"),
            TJS_W("MTLmr3m.ttf"),
            nullptr
        };
        for(const tjs_char **gf = game_fonts; *gf; ++gf) {
            if(TVPIsExistentStorageNoSearch(*gf)) {
                TVPEnumFontsProc(*gf);
                gameFontsScanned = true;
            }
        }
    }

    TVPInitFontNames();

    TVPFontNamePathInfo *info = nullptr;
    if(!fontname.IsEmpty() && fontname[0] == TJS_W('@')) { // vertical version
        info = TVPFontNames.Find(fontname.c_str() + 1);
    }
    if(!info) {
        info = TVPFontNames.Find(fontname);
    }
    if(!info && !fontname.IsEmpty()) {
        tjs_int space_idx = fontname.IndexOf(TJS_W(' '));
        if(space_idx >= 0) {
            ttstr family = fontname.SubString(0, space_idx);
            info = TVPFontNames.Find(family);
        }
    }
    if(!info && !fontname.IsEmpty()) {
        ttstr ttf_name = fontname + TJS_W(".ttf");
        if(TVPIsExistentStorageNoSearch(ttf_name)) {
            TVPEnumFontsProc(ttf_name);
            info = TVPFontNames.Find(fontname);
        }
    }
    if(!info) {
        info = TVPFontNames.Find(TJS_W("Signika Negative Medium"));
    }
    if(!info) {
        info = TVPFontNames.Find(TJS_W("Signika Negative"));
    }
    if(!info) {
        info = TVPFontNames.Find(TJS_W("user"));
    }
    if(!info && !TVPDefaultFontName.IsEmpty()) {
        info = TVPFontNames.Find(TVPDefaultFontName);
    }
    return info;
}

tjs_uint32 tTVPttstrHash::Make(const ttstr &val) {
    const tjs_char *ptr = val.c_str();
    if(*ptr == 0)
        return 0;
    tjs_uint32 v = 0;
    while(*ptr) {
        v += *ptr;
        v += (v << 10);
        v ^= (v >> 6);
        ptr++;
    }
    v += (v << 3);
    v ^= (v >> 11);
    v += (v << 15);
    if(!v)
        v = (tjs_uint32)-1;
    return v;
}
