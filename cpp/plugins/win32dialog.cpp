#include "ncbind.hpp"

#define NCB_MODULE_NAME TJS_W("win32dialog.dll")

// The Windows dialog plugin is not available on the other platforms.  Games
// nevertheless subclass WIN32Dialog in TJS and use it for small modal forms,
// most importantly System.inputString (bookmark notes, tag names, ...).
// A messageBox-only stub left those subclasses without Header/Items/Bitmap,
// open/close or item accessors; on iOS the form then died in finalize with
// 'Member "allBitmaps" does not exist' instead of returning the entered text.
//
// Keep a small, complete-enough TJS implementation here: remember the
// template and item values the subclass builds, show the platform's native
// input box for an edit item, and make every other operation a safe no-op.
// The native System.inputString is captured before a game script can replace
// it with a WIN32Dialog-based version, so open() never recurses into itself.
static const tjs_char *WIN32DialogScript = TJS_W(R"(
var _krkr2NativeInputString = System.inputString;

class WIN32Dialog {
    var _header;
    var _templateItems = [];
    var _itemTexts = %[];
    var _itemInts = %[];
    var _result = 2;

    class Header {
        var data;
        var dlgItems = 0;
        function store(arg) { data = arg; }
    }

    class Items {
        var data;
        function store(arg) { data = arg; }
    }

    class Bitmap {
        var source;
        function Bitmap(arg) { source = arg; }
        function finalize() { source = void; }
    }

    function WIN32Dialog(arg) {}
    function finalize() {}

    function messageBox(message, caption, type) {
        return !System.inform(message, caption, 2);
    }

    function makeTemplate(header, items*) {
        _header = header;
        _templateItems = items;
    }

    function loadResource(arg0, arg1) {}
    function onInit() { return 1; }
    function onCommand() { return 0; }
    function onSize() { return 0; }
    function onHScroll() { return 0; }
    function onVScroll() { return 0; }
    function onNotify() { return 0; }

    function getItem(id) { return id; }
    function setItemInt(id, value) { _itemInts[id] = value; return 1; }
    function getItemInt(id) {
        return typeof _itemInts[id] == "undefined" ? 0 : _itemInts[id];
    }
    function setItemText(id, value) { _itemTexts[id] = string(value); return 1; }
    function getItemText(id) {
        return typeof _itemTexts[id] == "undefined" ? "" : _itemTexts[id];
    }
    function setItemEnabled(id, value) { return 1; }
    function getItemEnabled(id) { return 1; }
    function setItemFocus(id) { return 1; }
    function setItemPos(id, x, y) { return 1; }
    function setItemSize(id, w, h) { return 1; }
    function getItemLeft(id) { return 0; }
    function getItemTop(id) { return 0; }
    function getItemWidth(id) { return 0; }
    function getItemHeight(id) { return 0; }
    function setItemBitmap(id, bitmap) { return 1; }
    function sendItemMessage(id, message, wparam, lparam) { return 0; }
    function getOctetAddress(arg) { return 0; }
    function getStringAddress(arg) { return 0; }
    function getStringFromAddress(arg) { return ""; }

    function _itemData(item) {
        if (typeof item == "Object" && item && typeof item.data == "Object")
            return item.data;
        return void;
    }

    function open(parent) {
        try { onInit(); } catch (e) {}

        var title = "Dialog";
        if (typeof _header == "Object" && _header &&
            typeof _header.data == "Object" && _header.data.title != "")
            title = string(_header.data.title);

        var prompt = "";
        var editId = void;
        var initial = "";
        for (var i = 0; i < _templateItems.count; i++) {
            var data = _itemData(_templateItems[i]);
            if (data === void) continue;
            var cls = data.windowClass;
            if (typeof cls == "String") cls = cls.toLowerCase();
            if ((cls == "edit" || cls == "edittext") && editId === void) {
                editId = data.id;
                initial = getItemText(editId);
                if (initial == "" && typeof data.text == "String")
                    initial = data.text;
            } else if ((cls == "static" || cls == "ltext" ||
                        cls == "rtext" || cls == "ctext") &&
                       prompt == "" && typeof data.text == "String") {
                prompt = data.text;
            }
        }

        if (editId !== void &&
            typeof _krkr2NativeInputString == "Function") {
            var entered = _krkr2NativeInputString(title, prompt, initial);
            if (typeof entered == "String") {
                _itemTexts[editId] = entered;
                _result = 1;
            } else {
                _result = 2;
            }
        } else {
            _result = 2;
        }

        try { close(_result); } catch (e) {}
        return _result;
    }

    function close(result) {
        if (typeof result == "Integer") _result = result;
        return _result;
    }
}
)");

static void InitPlugin_WIN32Dialog() {
    TVPExecuteScript(WIN32DialogScript);
}

NCB_PRE_REGIST_CALLBACK(InitPlugin_WIN32Dialog);
