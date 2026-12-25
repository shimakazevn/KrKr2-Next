//---------------------------------------------------------------------------
/*
        TVP2 ( T Visual Presenter 2 )  A script authoring tool
        Copyright (C) 2000 W.Dee <dee@kikyou.info> and contributors

        See details of license at "license.txt"
*/
//---------------------------------------------------------------------------
// File Selector dialog box
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

// #include <cderr.h>
// #include <commdlg.h>

#include "../MsgIntf.h"
#include "StorageImpl.h"
#include "WindowImpl.h"
#include "SysInitIntf.h"
#include "DebugIntf.h"

#include "TVPScreen.h"
#include "../../environ/SavedPicture.h"

#include <algorithm>
#include <ctime>
#include <string_view>
#include <spdlog/spdlog.h>

std::string TVPShowFileSelector(const std::string &title,
                                const std::string &filename,
                                std::string initdir, bool issave);

//---------------------------------------------------------------------------
// TVPSelectFile related
//---------------------------------------------------------------------------
#define TVP_OLD_OFN_STRUCT_SIZE 76
//---------------------------------------------------------------------------
#if 0
static tjs_int TVPLastScreenWidth = 0;
static tjs_int TVPLastScreenHeight = 0;
static tjs_int TVPLastOFNLeft = -30000;
static tjs_int TVPLastOFNTop = -30000;
static UINT_PTR APIENTRY TVPOFNHookProc(HWND hdlg, UINT uiMsg, WPARAM wParam,
    LPARAM lParam)
{
    if(uiMsg == WM_INITDIALOG)
    {
        int left, top;
        HWND parent = GetParent(hdlg);
        if((TVPLastOFNLeft == -30000 && TVPLastOFNTop == -30000) ||
            TVPLastScreenWidth != tTVPScreen::GetWidth() || TVPLastScreenHeight != tTVPScreen::GetHeight() )
        {
            // center the window
            RECT rect;
            GetWindowRect(parent, &rect);
            left = ((tTVPScreen::GetWidth() - rect.right + rect.left) / 2);
            top = ((tTVPScreen::GetHeight() - rect.bottom + rect.top) / 3);
        }
        else
        {
            // set last position
            left = TVPLastOFNLeft;
            top = TVPLastOFNTop;
        }

        TVPLastScreenWidth = tTVPScreen::GetWidth();
        TVPLastScreenHeight = tTVPScreen::GetHeight();

        SetWindowPos(parent, 0,
            left,
            top,
            0, 0, SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOZORDER);
    }
    else if(uiMsg == WM_DESTROY ||
        (uiMsg == WM_NOTIFY && ((OFNOTIFY*)lParam)->hdr.code == CDN_FILEOK))
    {
        HWND parent = GetParent(hdlg);
        RECT rect;
        GetWindowRect(parent, &rect);
        TVPLastOFNLeft = rect.left;
        TVPLastOFNTop = rect.top;
    }
    return 0;
}
//---------------------------------------------------------------------------
static void TVPPushFilterPair(std::vector<std::wstring> &filters, std::wstring filter)
{
    std::wstring::size_type vpos = filter.find_first_of(L"|");
    if( vpos != std::wstring::npos )
    {
        std::wstring name = filter.substr(0, vpos);
        std::wstring wild = filter.c_str() + vpos+1;
        filters.push_back(name);
        filters.push_back(wild);
    }
    else
    {
        filters.push_back(filter);
        filters.push_back(filter);
    }
}
#endif

//---------------------------------------------------------------------------
extern ttstr TVPDataPath;

// A phone has no box to choose a place in. A game that wants to save a picture gets one without being asked back: the name it proposes, with
// the time where that has none, in the folder "screenshots" beside that of the saves. Empty for anything that is no picture.
static ttstr TVPPlaceForPicture(ttstr name, const ttstr &ext) {
    static const tjs_char *const pictures[] = { TJS_W(".png"), TJS_W(".bmp"), TJS_W(".jpg"), TJS_W(".jpeg"), TJS_W(".tlg") };
    name = TVPExtractStorageName(name);
    ttstr type = TVPExtractStorageExt(name);
    const auto known = [&] {
        ttstr lower(type);
        lower.ToLowerCase();
        return std::any_of(std::begin(pictures), std::end(pictures), [&](const tjs_char *p) { return lower == p; });
    };
    if(known()) name = ttstr(name.c_str(), name.GetLen() - type.GetLen());
    else {
        type = ext.IsEmpty() || ext[0] == TJS_W('.') ? ext : TJS_W(".") + ext;
        if(!known()) return ttstr();
    }
    std::u16string clean;
    int digits = 0, most = 0; // a row of eight is a date
    for(tjs_int i = 0; i < name.GetLen() && clean.size() < 60; ++i) { // 60 letters of three bytes are what a file system takes, with the rest
        const auto c = static_cast<char16_t>(name[i]);
        digits = c >= u'0' && c <= u'9' ? digits + 1 : 0, most = std::max(most, digits);
        clean += c < 0x20 || std::u16string_view(u"/\\:*?\"<>|").find(c) != std::u16string_view::npos ? u'_' : c;
    }
    while(!clean.empty() && (clean.back() == u' ' || clean.back() == u'.' || (clean.back() >= 0xD800 && clean.back() < 0xDC00))) clean.pop_back();
    if(clean.empty()) clean = u"screenshot";
    if(most < 8) {
        const std::time_t now = std::time(nullptr);
        char at[32] = "";
        if(const std::tm *t = std::localtime(&now)) std::strftime(at, sizeof at, "_%Y%m%d_%H%M%S", t);
        for(const char *p = at; *p; ++p) clean += static_cast<char16_t>(*p);
    }
    ttstr folder = TVPDataPath;
    while(folder.GetLen() && folder.GetLastChar() == TJS_W('/')) folder = ttstr(folder.c_str(), folder.GetLen() - 1);
    folder = TVPExtractStoragePath(folder) + TJS_W("screenshots/");
    TVPGetLocalName(folder);
    if(!TVPCheckExistentLocalFolder(folder) && !TVPCreateFolders(folder)) return ttstr();
    if(folder.GetLastChar() != TJS_W('/')) folder += TJS_W("/");
    const ttstr stem = folder + ttstr(reinterpret_cast<const tjs_char *>(clean.c_str()));
    ttstr place = stem + type;
    for(tjs_int n = 2; TVPCheckExistentLocalFile(place); ++n) place = stem + TJS_W("_") + ttstr(n) + type;
    return place;
}

bool TVPSelectFile(iTJSDispatch2 *params) {
    // show open dialog box
    // NOTE: currently this only shows ANSI version of file open
    // dialog.
    tTJSVariant val;
    std::string initialdir;
    std::string title;
    std::string defaultext;
#if 0
    wchar_t* filter = nullptr;
    wchar_t* filename = nullptr;

    BOOL result;

    try
    {
        // prepare OPENFILENAME structure

        OPENFILENAME ofn;
        memset(&ofn, 0, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = TVPGetModalWindowOwnerHandle();
        if( ofn.hwndOwner == INVALID_HANDLE_VALUE ) {
            ofn.hwndOwner = nullptr;
        }
        ofn.hInstance = nullptr;

        // set application window position to current window position


        // get filter
        ofn.lpstrFilter = nullptr;

        if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("filter"), 0,
            &val, params)))
        {
            std::vector<std::wstring> filterlist;
            if(val.Type() != tvtObject)
            {
                TVPPushFilterPair(filterlist, ttstr(val).AsStdString());
            }
            else
            {
                iTJSDispatch2 * array = val.AsObjectNoAddRef();
                tjs_int count;
                tTJSVariant tmp;
                if(TJS_SUCCEEDED(array->PropGet(TJS_MEMBERMUSTEXIST,
                    TJS_W("count"), 0, &tmp, array)))
                    count = tmp;
                else
                    count = 0;

                for(tjs_int i = 0; i < count; i++)
                {
                    if(TJS_SUCCEEDED(array->PropGetByNum(TJS_MEMBERMUSTEXIST,
                        i, &tmp, array)))
                    {
                        TVPPushFilterPair(filterlist, ttstr(tmp).AsStdString());
                    }
                }
            }

            // create filter buffer
            tjs_int bufsize = 2;
            for(std::vector<std::wstring>::iterator i = filterlist.begin(); i != filterlist.end(); i++)
            {
                bufsize += (tjs_int)(i->length() + 1);
            }

            filter = new wchar_t[bufsize];

            wchar_t* p = filter;
            for(std::vector<std::wstring>::iterator i = filterlist.begin(); i != filterlist.end(); i++)
            {
                TJS_strcpy(p, i->c_str());
                p += i->length() + 1;
            }
            *(p++) = 0;
            *(p++) = 0;

            ofn.lpstrFilter = filter;
        }

        ofn.lpstrCustomFilter = nullptr;
        ofn.nMaxCustFilter = 0;

        if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("filterIndex"), 0, &val, params)))
            ofn.nFilterIndex = (tjs_int)val;
        else
            ofn.nFilterIndex = 0;

        // filenames
        filename = new wchar_t[MAX_PATH + 1];
         filename[0] = 0;

        if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("name"), 0, &val, params)))
        {
            ttstr lname(val);
            if(!lname.IsEmpty())
            {
                lname = TVPNormalizeStorageName(lname);
                TVPGetLocalName(lname);
                std::wstring name = lname.AsStdString();
                TJS_strncpy(filename, name.c_str(), MAX_PATH);
                filename[MAX_PATH] = 0;
            }
        }

        ofn.lpstrFile = filename;
        ofn.nMaxFile = MAX_PATH + 1;
        ofn.lpstrFileTitle = nullptr;
        ofn.nMaxFileTitle = 0;

        // initial dir
        ofn.lpstrInitialDir = nullptr;
        if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("initialDir"), 0, &val, params)))
        {
            ttstr lname(val);
            if(!lname.IsEmpty())
            {
                lname = TVPNormalizeStorageName(lname);
                TVPGetLocalName(lname);
                initialdir = lname.AsStdString();
                ofn.lpstrInitialDir = initialdir.c_str();
            }
        }

        // title
        if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("title"), 0, &val, params)))
        {
            title = ttstr(val).AsStdString();
            ofn.lpstrTitle = title.c_str();
        }
        else
        {
            ofn.lpstrTitle = nullptr;
        }

        // flags
        bool issave = false;
        if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("save"), 0, &val, params)))
            issave = val.operator bool();

        ofn.Flags = OFN_ENABLEHOOK|OFN_EXPLORER|OFN_NOCHANGEDIR|
            OFN_PATHMUSTEXIST|OFN_HIDEREADONLY|OFN_ENABLESIZING;


        if(!issave)
            ofn.Flags |= OFN_FILEMUSTEXIST;
        else
            ofn.Flags |= OFN_OVERWRITEPROMPT;

        // default extension
        if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("defaultExt"), 0, &val, params)))
        {
            defaultext = ttstr(val).AsStdString();
            ofn.lpstrDefExt = defaultext.c_str();
        }
        else
        {
            ofn.lpstrDefExt = nullptr;
        }

        // hook proc
        ofn.lpfnHook = TVPOFNHookProc;

        // show dialog box
        if(!issave)
            result = GetOpenFileName(&ofn);
        else
            result = GetSaveFileName(&ofn);


        if(!result && CommDlgExtendedError() == CDERR_STRUCTSIZE)
        {
            // for old windows
            // set lStructSize to old Windows' structure size
            ofn.lStructSize = TVP_OLD_OFN_STRUCT_SIZE;
            if(!issave)
                result = GetOpenFileName(&ofn);
            else
                result = GetSaveFileName(&ofn);
        }

        if(result)
        {
            // returns some informations

            // filter index
            val = (tjs_int)ofn.nFilterIndex;
            params->PropSet(TJS_MEMBERENSURE, TJS_W("filterIndex"), 0, &val, params);

            // file name
            val = TVPNormalizeStorageName(ttstr(filename));
            params->PropSet(TJS_MEMBERENSURE, TJS_W("name"), 0, &val, params);
        }

    }
    catch(...)
    {
        if(filter) delete [] filter;
        if(filename) delete [] filename;
        throw;
    }

    delete [] filter;
    delete [] filename;

    return 0!=result;
#endif

    std::string filename;
    std::string result;

    if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("save"), nullptr, &val, params)) && val.operator bool()) {
        ttstr name, ext;
        if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("name"), nullptr, &val, params)) && val.Type() != tvtVoid) name = val;
        if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("defaultExt"), nullptr, &val, params)) && val.Type() != tvtVoid) ext = val;
        if(ext.IsEmpty() && TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("filter"), nullptr, &val, params))) {
            tTJSVariant first = val; // "what it is(*.png)|*.png", or a list of such
            if(val.Type() == tvtObject && (!val.AsObjectNoAddRef() || TJS_FAILED(val.AsObjectNoAddRef()->PropGetByNum(TJS_MEMBERMUSTEXIST, 0, &first, val.AsObjectNoAddRef())))) first.Clear();
            if(first.Type() == tvtString) {
                ttstr filter(first);
                filter.ToLowerCase();
                for(const tjs_char *one : { TJS_W(".png"), TJS_W(".bmp"), TJS_W(".jpg") })
                    if(ext.IsEmpty() && TJS_strstr(filter.c_str(), one)) ext = one;
            }
        }
        const ttstr place = TVPPlaceForPicture(name, ext);
        spdlog::info("a picture to save: name of {} letters, type of {}, {}", name.GetLen(), ext.GetLen(), place.IsEmpty() ? "NO PLACE" : "placed");
        if(!place.IsEmpty()) {
            val = static_cast<tjs_int>(1);
            params->PropSet(TJS_MEMBERENSURE, TJS_W("filterIndex"), nullptr, &val, params);
            SavedPicture::expect(place.AsStdString());
            val = TVPNormalizeStorageName(place);
            params->PropSet(TJS_MEMBERENSURE, TJS_W("name"), nullptr, &val, params);
            return true;
        }
    }

    // get filter
    if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("filter"),
                                     nullptr, &val, params))) {
    }

    // 		if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST,
    // TJS_W("filterIndex"), 0, 			&val, params)))
    // ofn.nFilterIndex = (tjs_int)val; 		else ofn.nFilterIndex =
    // 0;

    // initial dir
    if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("initialDir"),
                                     nullptr, &val, params))) {
        ttstr lname(val);
        if(!lname.IsEmpty()) {
            TVPGetLocalName(lname);
            initialdir = tTJSNarrowStringHolder(lname.c_str());
        }
    }

    // default extension
    if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("defaultExt"),
                                     nullptr, &val, params))) {
        defaultext = tTJSNarrowStringHolder(
            val.AsStringNoAddRef()->operator const tjs_char *());
    }

    // filenames
    if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("name"),
                                     nullptr, &val, params))) {
        ttstr lname(val);
        if(!lname.IsEmpty()) {
            if(lname.IndexOf('/') >= 0) {
                lname = TVPNormalizeStorageName(lname);
                TVPGetLocalName(lname);
                ttstr path = TVPExtractStoragePath(lname);
                ttstr name = TVPExtractStorageName(lname);
                lname = name;
                initialdir = path.AsStdString();
            } else {
            }

            if(!defaultext.empty() && TVPExtractStorageExt(lname).IsEmpty()) {
                if(defaultext[0] != '.')
                    lname += TJS_W(".");
                lname += defaultext.c_str();
            }
            filename = tTJSNarrowStringHolder(lname.c_str());
        }
    }

    // title
    if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("title"),
                                     nullptr, &val, params))) {
        title = tTJSNarrowStringHolder(
            val.AsStringNoAddRef()->operator const tjs_char *());
    }

    // flags
    bool issave = false;
    if(TJS_SUCCEEDED(params->PropGet(TJS_MEMBERMUSTEXIST, TJS_W("save"),
                                     nullptr, &val, params)))
        issave = val.operator bool();

    // show dialog box
    result = TVPShowFileSelector(title, filename, initialdir, issave);

    if(!result.empty()) {
        // returns some informations

        // filter index
        val = (tjs_int)0;
        params->PropSet(TJS_MEMBERENSURE, TJS_W("filterIndex"), nullptr, &val,
                        params);

        // file name
        ttstr tresult = TVPNormalizeStorageName(ttstr(result.c_str()));
        val = tresult;
        params->PropSet(TJS_MEMBERENSURE, TJS_W("name"), nullptr, &val, params);
        return true;
    }

    return false;
}
//---------------------------------------------------------------------------
