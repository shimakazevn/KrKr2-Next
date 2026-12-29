
#include "ncbind.hpp"
#include "Platform.h"
#include "tjsArray.h"
#include "tjsDictionary.h"

#include <vector>

#ifndef TJS_INTF_METHOD
#define TJS_INTF_METHOD
#endif

#define NCB_MODULE_NAME TJS_W("win32dialog.dll")

namespace {

static ttstr StripCarriageReturn(const ttstr &src) {
    std::basic_string<tjs_char> out;
    const tjs_char *p = src.c_str();
    const size_t len = static_cast<size_t>(src.length());
    out.reserve(len);
    for(size_t i = 0; i < len; ++i) {
        if(p[i] != TJS_W('\r')) {
            out.push_back(p[i]);
        }
    }
    return ttstr(out.c_str());
}

struct tWIN32DialogNative {
    static tjs_error TJS_INTF_METHOD showInputBox(tTJSVariant *result, tjs_int count,
                                                  tTJSVariant **param, iTJSDispatch2 *) {
        if(count < 3)
            return TJS_E_BADPARAMCOUNT;
        ttstr caption(*param[0]);
        ttstr prompt(*param[1]);
        ttstr text = StripCarriageReturn(*param[2]);

        std::vector<ttstr> vecButtons;
        if(count >= 4 && param[3]->Type() == tvtObject && param[3]->AsObjectNoAddRef()) {
            tTJSVariantClosure arr = param[3]->AsObjectClosureNoAddRef();
            tTJSVariant countVar;
            if(TJS_SUCCEEDED(arr.PropGet(0, TJS_W("count"), nullptr, &countVar, nullptr))) {
                const tjs_int btnCount = static_cast<tjs_int>(countVar);
                for(tjs_int i = 0; i < btnCount; ++i) {
                    tTJSVariant item;
                    if(TJS_SUCCEEDED(arr.PropGetByNum(0, i, &item, nullptr))) {
                        vecButtons.emplace_back(ttstr(item));
                    }
                }
            }
        }
        if(vecButtons.empty()) {
            vecButtons.emplace_back(TJS_W("OK"));
            vecButtons.emplace_back(TJS_W("Cancel"));
        }

        const int ret = TVPShowSimpleInputBox(text, caption, prompt, vecButtons);
        text = StripCarriageReturn(text);

        if(result) {
            iTJSDispatch2 *dict = TJSCreateDictionaryObject();
            tTJSVariant btnVal(static_cast<tjs_int64>(ret));
            tTJSVariant textVal(text);
            dict->PropSet(TJS_MEMBERENSURE, TJS_W("button"), nullptr, &btnVal, dict);
            dict->PropSet(TJS_MEMBERENSURE, TJS_W("text"), nullptr, &textVal, dict);
            *result = tTJSVariant(dict, dict);
            dict->Release();
        }
        return TJS_S_OK;
    }
};

} // namespace

static void InitPlugin_WIN32Dialog() {
    TVPExecuteScript(TJS_W(R"TJS(
class WIN32Dialog {
    // Dialog result codes
    var IDOK = 1;
    var IDCANCEL = 2;
    var IDABORT = 3;

    // Control classes
    var BUTTON = 0x0080;
    var EDIT = 0x0081;
    var STATIC = 0x0082;
    var LISTBOX = 0x0083;
    var SCROLLBAR = 0x0084;
    var COMBOBOX = 0x0085;
    var TRACKBAR = "msctls_trackbar32";
    var LISTVIEW = "SysListView32";

    // Window / dialog styles
    var WS_POPUP = 0x80000000;
    var WS_VISIBLE = 0x10000000;
    var WS_CAPTION = 0x00C00000;
    var WS_BORDER = 0x00800000;
    var WS_VSCROLL = 0x00200000;
    var WS_HSCROLL = 0x00100000;
    var WS_SYSMENU = 0x00080000;
    var WS_GROUP = 0x00020000;
    var WS_TABSTOP = 0x00010000;
    var DS_SETFONT = 0x0040;
    var DS_MODALFRAME = 0x0080;
    var DS_CENTER = 0x0800;
    var FW_NORMAL = 400;

    // Edit styles / messages
    var ES_LEFT = 0x0000;
    var ES_MULTILINE = 0x0004;
    var ES_AUTOVSCROLL = 0x0040;
    var ES_AUTOHSCROLL = 0x0080;
    var ES_WANTRETURN = 0x1000;
    var EM_SETSEL = 0x00B1;

    // Button styles / messages
    var BS_PUSHBUTTON = 0x0000;
    var BS_DEFPUSHBUTTON = 0x0001;
    var BS_CHECKBOX = 0x0002;
    var BS_AUTOCHECKBOX = 0x0003;
    var BS_RADIOBUTTON = 0x0004;
    var BS_GROUPBOX = 0x0007;
    var BS_AUTORADIOBUTTON = 0x0009;
    var BN_CLICKED = 0;
    var BM_GETCHECK = 0x00F0;
    var BM_SETCHECK = 0x00F1;
    var BM_GETSTATE = 0x00F2;

    // Static styles
    var SS_LEFT = 0x0000;
    var SS_CENTER = 0x0001;
    var SS_RIGHT = 0x0002;
    var SS_ICON = 0x0003;
    var SS_BITMAP = 0x000E;
    var SS_CENTERIMAGE = 0x0200;
    var SS_SUNKEN = 0x1000;

    // ListBox / ComboBox / ScrollBar / TrackBar / ListView
    var LBS_NOTIFY = 0x0001;
    var LBS_MULTIPLESEL = 0x0008;
    var LB_ADDSTRING = 0x0180;
    var LB_SETCURSEL = 0x0186;
    var LB_GETSEL = 0x0187;
    var LB_GETCURSEL = 0x0188;
    var LB_GETCOUNT = 0x018B;

    var CBS_SIMPLE = 0x0001;
    var CBS_DROPDOWN = 0x0002;
    var CBS_DROPDOWNLIST = 0x0003;
    var CB_LIMITTEXT = 0x0141;
    var CB_ADDSTRING = 0x0143;
    var CB_GETCURSEL = 0x0147;
    var CB_SETCURSEL = 0x014E;

    var SBM_GETPOS = 0x00E1;

    var TBS_HORZ = 0x0000;
    var TBS_AUTOTICKS = 0x0001;
    var TBM_GETPOS = 0x0400;
    var TBM_SETPOS = 0x0405;
    var TBM_SETRANGEMIN = 0x0407;
    var TBM_SETRANGEMAX = 0x0408;
    var TBM_SETTICFREQ = 0x0414;

    var LVS_REPORT = 0x0001;
    var LVS_EX_GRIDLINES = 0x0001;
    var LVM_DELETEALLITEMS = 0x1009;
    var LVM_DELETECOLUMN = 0x101C;
    var LVM_INSERTCOLUMNW = 0x1061;

    class Header {
        var data;
        var title = "";
        var style = 0;
        var dlgItems = 0;
        var x = 0;
        var y = 0;
        var cx = 0;
        var cy = 0;
        var pointSize = 9;
        var typeFace = "";
        function Header() {}
        function finalize() {}
        function store(dic) {
            data = dic;
            if (typeof dic == "Object" && dic !== null) {
                if (dic.title !== void) title = string(dic.title);
                if (dic.style !== void) style = int(dic.style);
                if (dic.cx !== void) cx = int(dic.cx);
                if (dic.cy !== void) cy = int(dic.cy);
                if (dic.x !== void) x = int(dic.x);
                if (dic.y !== void) y = int(dic.y);
            }
        }
    }

    class Items {
        var data;
        var text = "";
        var id = -1;
        var windowClass = 0;
        var title = "";
        var style = 0;
        var exStyle = 0;
        var x = 0;
        var y = 0;
        var cx = 0;
        var cy = 0;
        function Items() {}
        function finalize() {}
        function store(dic) {
            data = dic;
            if (typeof dic == "Object" && dic !== null) {
                if (dic.id !== void) id = int(dic.id);
                if (dic.windowClass !== void) windowClass = dic.windowClass;
                if (dic.title !== void) title = string(dic.title);
                if (dic.text !== void) { text = string(dic.text); if (title == "") title = text; }
                if (dic.style !== void) style = int(dic.style);
                if (dic.x !== void) x = int(dic.x);
                if (dic.y !== void) y = int(dic.y);
                if (dic.cx !== void) cx = int(dic.cx);
                if (dic.cy !== void) cy = int(dic.cy);
            }
        }
    }

    class Bitmap {
        var source;
        function Bitmap(layer) { source = layer; }
        function finalize() { source = void; }
    }

    var _tplTitle = "";
    var _tplItems = [];
    var _itemTexts = %[];
    var _itemInts = %[];
    var _itemEnabled = %[];
    var _result = 0;
    var modeless = false;
    var left = 0;
    var top = 0;
    var width = 320;
    var height = 200;

    function WIN32Dialog(owner) {}
    function finalize() {}

    function messageBox(message, caption, type) {
        return !System.inform(message, caption, 2);
    }

    function makeTemplate(header, items*) {
        _tplTitle = "";
        if (header !== void && header !== null) {
            if (header.title !== void && header.title != "") _tplTitle = string(header.title);
            else if (typeof header.data == "Object" && header.data &&
                     header.data.title !== void) _tplTitle = string(header.data.title);
        }
        _tplItems = [];
        for (var i = 0; i < items.count; ++i) {
            var it = items[i];
            if (it === void || it === null) continue;
            var src = (typeof it.data == "Object" && it.data) ? it.data : it;
            var itemTitle = "";
            if (src.title !== void) itemTitle = string(src.title);
            else if (src.text !== void) itemTitle = string(src.text);
            else if (it.title !== void) itemTitle = string(it.title);
            else if (it.text !== void) itemTitle = string(it.text);
            var copy = %[
                id: (src.id !== void) ? int(src.id) : ((it.id !== void) ? int(it.id) : -1),
                windowClass: (src.windowClass !== void) ? src.windowClass : it.windowClass,
                title: itemTitle,
                style: (src.style !== void) ? int(src.style) : 0,
                x: (src.x !== void) ? int(src.x) : 0,
                y: (src.y !== void) ? int(src.y) : 0,
                cx: (src.cx !== void) ? int(src.cx) : 0,
                cy: (src.cy !== void) ? int(src.cy) : 0
            ];
            _tplItems.add(copy);
            if (copy.id != -1 && _itemTexts[copy.id] === void) {
                _itemTexts[copy.id] = copy.title;
            }
        }
    }

    function _stripAmp(s) {
        if (s === void) return "";
        return string(s).replace(/&/g, "");
    }

    function _isClass(wc, numId, nameLower) {
        if (wc === numId) return true;
        if (typeof wc == "String" && wc.toLowerCase() == nameLower) return true;
        return false;
    }

    function setItemText(id, text) { _itemTexts[int(id)] = string(text); return true; }
    function getItemText(id) { var v = _itemTexts[int(id)]; return (v !== void) ? string(v) : ""; }
    function setItemInt(id, val) { _itemInts[int(id)] = int(val); return true; }
    function getItemInt(id) { var v = _itemInts[int(id)]; return (v !== void) ? int(v) : 0; }
    function setCheckBox(id, val) { _itemInts[int(id)] = val ? 1 : 0; return true; }
    function getCheckBox(id) { var v = _itemInts[int(id)]; return (v !== void) ? (int(v) != 0) : false; }
    function setItemEnabled(id, en) { _itemEnabled[int(id)] = !!en; return true; }
    function getItemEnabled(id) { var v = _itemEnabled[int(id)]; return (v !== void) ? !!v : true; }
    function setItemFocus(id) { return true; }
    function setItemPos(id, x, y) {}
    function setItemSize(id, w, h) {}
    function setPos(x, y) { left = x; top = y; }
    function getItemLeft(id) { return 0; }
    function getItemTop(id) { return 0; }
    function getItemWidth(id) { return 0; }
    function getItemHeight(id) { return 0; }
    function getItem(id) { return id; }
    function setItemBitmap(id, bmp) {}
    function loadResource(a, b) {}

    function sendItemMessage(id, msg, wp, lp) {
        var key = int(id);
        if (msg == BM_GETCHECK || msg == BM_GETSTATE) {
            var v = _itemInts[key];
            return (v !== void && int(v) != 0) ? 1 : 0;
        }
        if (msg == BM_SETCHECK) {
            _itemInts[key] = wp ? 1 : 0;
            return 0;
        }
        return 0;
    }

    function onInit() { return 1; }
    function onCommand(msg, wp, lp) { return 0; }
    function onSize() { return 0; }
    function onHScroll() { return 0; }
    function onVScroll() { return 0; }
    function onNotify() { return 0; }

    function close(res = IDCANCEL) {
        _result = res;
        return res;
    }

    function open(parent) {
        try { this.onInit(); } catch (e) {}

        var title = (_tplTitle != "") ? _tplTitle : System.title;
        var prompt = "";
        var editId = void;
        var okText = "OK";
        var cancelText = "Cancel";
        var revertId = void;
        var revertText = "";

        for (var i = 0; i < _tplItems.count; ++i) {
            var it = _tplItems[i];
            if (prompt == "" && (_isClass(it.windowClass, STATIC, "static") ||
                _isClass(it.windowClass, STATIC, "ltext") ||
                _isClass(it.windowClass, STATIC, "rtext") ||
                _isClass(it.windowClass, STATIC, "ctext")) && it.title != "") {
                prompt = _stripAmp(it.title);
            } else if (editId === void && (_isClass(it.windowClass, EDIT, "edit") ||
                _isClass(it.windowClass, EDIT, "edittext"))) {
                editId = it.id;
            } else if (_isClass(it.windowClass, BUTTON, "button")) {
                if (it.id == IDOK && it.title != "") {
                    okText = _stripAmp(it.title);
                } else if (it.id == IDCANCEL && it.title != "") {
                    cancelText = _stripAmp(it.title);
                } else if (revertId === void && it.id != IDOK && it.id != IDCANCEL && it.id >= 0 && (it.style & 0xF) <= 1) {
                    revertId = it.id;
                    revertText = _stripAmp(it.title);
                }
            }
        }

        if (editId !== void) {
            while (true) {
                var btns = (revertId !== void) ? [okText, cancelText, revertText] : [okText, cancelText];
                var curText = (_itemTexts[int(editId)] !== void) ? string(_itemTexts[int(editId)]) : "";
                var r = global.WIN32Dialog._showInputBox(title, prompt, curText, btns);
                if (r === void || r.button == 1 || r.button < 0) {
                    this.close(IDCANCEL);
                    return IDCANCEL;
                }
                if (r.button == 0) {
                    _itemTexts[int(editId)] = string(r.text);
                    this.close(IDOK);
                    return IDOK;
                }
                if (revertId !== void && r.button == 2) {
                    this.onCommand(0, (BN_CLICKED << 16) | revertId, 0);
                    continue;
                }
                this.close(IDCANCEL);
                return IDCANCEL;
            }
        } else {
            System.inform((prompt != "") ? prompt : title, title);
            this.close(IDOK);
            return IDOK;
        }
    }
}
WIN32Dialog.IDOK = 1;
WIN32Dialog.IDCANCEL = 2;
WIN32Dialog.IDABORT = 3;
WIN32Dialog.BUTTON = 0x0080;
WIN32Dialog.EDIT = 0x0081;
WIN32Dialog.STATIC = 0x0082;
WIN32Dialog.LISTBOX = 0x0083;
WIN32Dialog.SCROLLBAR = 0x0084;
WIN32Dialog.COMBOBOX = 0x0085;
WIN32Dialog.TRACKBAR = "msctls_trackbar32";
WIN32Dialog.LISTVIEW = "SysListView32";
)TJS"));
}

NCB_PRE_REGIST_CALLBACK(InitPlugin_WIN32Dialog);

NCB_ATTACH_CLASS(tWIN32DialogNative, WIN32Dialog) {
    RawCallback("_showInputBox", &Class::showInputBox, TJS_STATICMEMBER);
}
