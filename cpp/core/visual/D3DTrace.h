// EffectLog.h: which members and classes of the Direct3D interface a script looks for and does not find, told at once, for a game may
// end right after. Names of plugin classes and their members, types and counts only. Not for a release.
//   debug.krkr2.effectlog 1   tells them
//   debug.krkr2.d3dlax 1      and what DrawDeviceD3D lacks does nothing and gives void, instead of an error: to see all of it in one run
#pragma once
#include <cmath>
#include <cstring>
#include <array>
#include <map>
#include <set>
#include <string>
#include <spdlog/spdlog.h>
#ifdef __ANDROID__
#include <android/log.h>
#endif
#include "PerfSwitch.h"
#include "tjsArray.h"
#include "ScriptMgnIntf.h"
#include "LayerBitmapIntf.h"

struct D3DTrace {
    static bool &quiet() { static bool q = false; return q; } // while the engine itself looks for something
    static bool on() { return PERF_SWITCH("effectlog", 0) != 0; }
    static bool lax() { return PERF_SWITCH("d3dlax", 0) != 0; }
    static void say(const std::string &text) {
        if(!on()) return; // whoever calls
#ifdef __ANDROID__
        __android_log_print(ANDROID_LOG_INFO, "krkr2-effect", "effectlog d3d %s", text.c_str());
#else
        if(const auto log = spdlog::get("plugin")) log->info("effectlog d3d {}", text);
#endif
    }
    static void count(const std::string &what) { // the first time, and then the 10th, 100th, ...
        if(!on()) return;
        static std::map<std::string, int> seen;
        if(seen.size() >= 400 && !seen.count(what)) return;
        const int n = ++seen[what];
        if(n == 1 || n == 10 || n == 100 || n == 1000 || n == 10000) say(what + " x" + std::to_string(n));
    }
    // Which layer of Direct3D a figure is drawn for: its number, page and place in that; - for a figure on a layer of the script.
    static std::map<const void *, std::string> &canvases() { static std::map<const void *, std::string> m; return m; }
    static void canvas(const void *layer, size_t number, int plane, int front, int back) {
        if(on() && layer) canvases()[layer] = "L" + std::to_string(number) + "/plane" + std::to_string(plane) + "/" + std::to_string(front) + "," + std::to_string(back);
    }
    static std::string canvasOf(const void *layer) { const auto it = canvases().find(layer); return it == canvases().end() ? "-" : it->second; }
    // Which kind of name was asked for and which was found, without the name: plain, dx_, dxlow_
    static const char *prefix(const ttstr &name) { return name.StartsWith(TJS_W("dxlow_")) ? "dxlow_" : name.StartsWith(TJS_W("dx_")) ? "dx_" : "plain"; }
    static const char *type(const tTJSVariant &v) {
        switch(v.Type()) {
            case tvtVoid: return "void";
            case tvtObject: return v.AsObjectNoAddRef() ? "object" : "null";
            case tvtString: return "string";
            case tvtInteger: return "int";
            case tvtReal: return "real";
            default: return "octet";
        }
    }
    static std::string types(tjs_int n, tTJSVariant **p) {
        std::string s = "(";
        for(tjs_int i = 0; i < n; ++i) s += (i ? "," : "") + std::string(type(*p[i]));
        return s + ")";
    }
    static void asked(const ttstr &name, bool yes) {
        if(on()) count("DrawDeviceD3D.checkEnable(" + (name == TJS_W("emote") ? std::string("emote") : "another," + std::to_string(name.GetLen()) + " letters") + ") = " + (yes ? "1" : "0"));
    }
    // An object of the class itself, not of one that a script made from it: its own names would be told otherwise.
    static bool plain(iTJSDispatch2 *object) {
        tTJSVariant name;
        return object->ClassInstanceInfo(TJS_CII_GET, 1, &name) != TJS_S_OK;
    }
    static void called(const char *name, tjs_int n, tTJSVariant **p) { if(on()) count(name + types(n, p)); }
    static void set(const char *object, const char *what, tjs_int v, const char *kind) { if(on()) count(std::string(object) + "." + what + " = " + std::to_string(v) + ", " + kind); }
    static void made(const char *name, tjs_int n, tTJSVariant **p, iTJSDispatch2 *object) { if(on()) watch(object, name + types(n, p)); }
    static void watch(iTJSDispatch2 *object, const std::string &name = "DrawDeviceD3D") {
        if(!on() || !object) return;
        const bool own = plain(object);
        count("new " + name + (own ? "" : " for a class of the script"));
        if(!own) return;
        tTJSVariant missed(TJS_W("missing"));
        object->ClassInstanceInfo(TJS_CII_SET_MISSING, 0, &missed);
    }
    // How the picture of the screen is laid, each kind once: P primary layers and L layers of Direct3D by number, the lowest first
    template <typename List, typename Layers>
    static void laid(const List &list, size_t managers, const Layers &layers, bool turning) {
        if(!on()) return;
        std::string s;
        size_t pictures = 0, figures = 0;
        for(size_t i = 0; i < list.size() && i < 12; ++i) s += std::string(i ? " " : "") + (list[i].floor ? "P" : "L") + std::to_string(list[i].at) + ":" + std::to_string(list[i].index);
        for(const auto *l : layers) pictures += l->pictures.size(), figures += l->canvases.size();
        count("laid " + (s.empty() ? std::string("nothing") : s) + " | of P=" + std::to_string(managers) + " L=" + std::to_string(layers.size()) + " pictures=" + std::to_string(pictures) + " figures=" + std::to_string(figures) + (turning ? " turning" : ""));
    }
    // One picture of a D3DLayer, once for each image: its size in hundredths of the screen, how it is laid on, and how many hundredths of its
    // middle, of its rim and of its corners are covered. A round frame has a rim, but neither a middle nor corners.
    template <typename Bitmap>
    static void picture(size_t layer, tjs_int index, const Bitmap *image, const tTVPRect &part, double across, double down, tjs_int w, tjs_int h, tjs_int blend, tjs_int opacity) {
        static std::set<std::string> told;
        if(!on() || !image || w <= 0 || h <= 0 || told.size() >= 300) return;
        const std::string key = std::to_string(reinterpret_cast<uintptr_t>(image)) + "/" + std::to_string(part.left) + "," + std::to_string(part.top) + "," + std::to_string(part.right) + "," + std::to_string(part.bottom) + "/" + std::to_string(blend);
        if(!told.insert(key).second) return;
        Bitmap small(8, 8, 32);
        small.StretchBlt(tTVPRect(0, 0, 8, 8), tTVPRect(0, 0, 8, 8), image, part, bmCopy, 255, false, stNearest);
        int n[3] = {}, on[3] = {}, soft = 0;
        for(int y = 0; y < 8; ++y)
            for(int x = 0; x < 8; ++x) {
                const int dx = x < 4 ? 3 - x : x - 4, dy = y < 4 ? 3 - y : y - 4, k = dx >= 2 && dy >= 2 ? 2 : dx >= 2 || dy >= 2 ? 1 : 0;
                const unsigned alpha = small.GetPoint(x, y) >> 24;
                ++n[k], on[k] += alpha > 127, soft += alpha > 0 && alpha < 255;
            }
        say("picture L" + std::to_string(layer) + ":" + std::to_string(index) + " " + std::to_string(static_cast<int>(std::lround(part.get_width() * across * 100 / w))) + "x" + std::to_string(static_cast<int>(std::lround(part.get_height() * down * 100 / h))) + "% wide/high=" +
            std::to_string(static_cast<int>(std::lround(part.get_width() * across * 100 / std::max(1e-6, part.get_height() * down)))) + "% blend=" + std::to_string(blend) + " opacity=" + std::to_string(opacity) + " covered middle,rim,corners=" +
            std::to_string(on[0] * 100 / n[0]) + "," + std::to_string(on[1] * 100 / n[1]) + "," + std::to_string(on[2] * 100 / n[2]) + " soft=" + std::to_string(soft * 100 / 64));
    }
    // Members of other versions of the bridge that this one does not have. A log only tells their number here (HANDOFF.md has the list), what
    // asked for them, how often, the types of what was given, and whether a call wanted an answer.
    static constexpr int kWatched = 19;
    static int numberOf(const std::string &s) {
        static const std::map<std::string, int> all{
            { "assignState", 1 }, { "countVariables", 2 }, { "getVariableLabelAt", 3 }, { "countVariableFrameAt", 4 }, { "getVariableFrameLabelAt", 5 },
            { "getVariableFrameValueAt", 6 }, { "getOuterForce", 7 }, { "setTransformOrderMask", 8 }, { "getTransformOrderMask", 8 }, { "transformOrderMask", 8 },
            { "setVariableDiff", 9 }, { "getVariableDiff", 9 }, { "addUserDefinedVariable", 10 }, { "setChara", 11 }, { "allPlaying", 12 }, { "setOuterRot", 13 },
            { "getOuterRot", 13 }, { "outerRot", 13 }, { "setAngleRad", 13 }, { "getAngleRad", 13 }, { "angleRad", 13 }, { "getSDKVersion", 14 }, { "getBuildDateTime", 14 },
            { "D3DMotionPlayer", 15 }, { "captureEx", 16 }, { "resetDevice", 17 }, { "lmaskMode", 18 }, { "name", 19 } };
        if(const auto it = all.find(s); it != all.end()) return it->second;
        return s.find("haraProfile") != std::string::npos ? 11 : 0;
    }
    struct Asked { int reads = 0, calls = 0, wanted = 0, sets = 0; };
    static std::array<Asked, kWatched + 1> &asks() { static std::array<Asked, kWatched + 1> a; return a; }
    static const char *kindOf(iTJSDispatch2 *object) {
        tTJSVariant kind;
        int n = 0;
        for(; object && n < 8 && object->ClassInstanceInfo(TJS_CII_GET, n, &kind) == TJS_S_OK; ++n) { // a class of a script can stand on one of these
            const std::string s = ttstr(kind).AsStdString();
            if(s == "D3DEmotePlayer") return "figure";
            if(s == "DrawDeviceD3D") return "device";
            if(s == "D3DLayer") return "layer";
            if(s == "Player" || s == "EmotePlayer") return "player";
        }
        return n ? "another class" : "no object of a class";
    }
    static bool watched(const tjs_char *name, iTJSDispatch2 *object, bool call, bool wanted, tjs_int n, tTJSVariant **p) {
        if(quiet()) return false;
        const int i = numberOf(ttstr(name).AsStdString());
        if(!i) return false;
        const std::string kind = kindOf(object);
        if(i == 19 && kind != "device") return false; // every other thing has a name
        auto &a = asks()[static_cast<size_t>(i)];
        ++(call ? a.calls : a.reads), a.wanted += call && wanted;
        count("item " + std::to_string(i) + (call ? " called" + types(n, p) + (wanted ? ", answer wanted" : ", answer not wanted") : std::string(" read")) + " on: " + kind);
        return true;
    }
    static std::string watchedSoFar() {
        std::string s;
        for(int i = 1; i <= kWatched; ++i)
            if(const auto &a = asks()[static_cast<size_t>(i)]; a.reads || a.calls || a.sets)
                s += " " + std::to_string(i) + ":read=" + std::to_string(a.reads) + ",called=" + std::to_string(a.calls) + ",wanted=" + std::to_string(a.wanted) + ",set=" + std::to_string(a.sets);
        return "of=" + std::to_string(kWatched) + " asked:" + (s.empty() ? " -" : s);
    }
    // Stands in for a member that is not there.
    class Nothing : public tTJSDispatch {
        std::string _name;

    public:
        explicit Nothing(std::string name) : _name(std::move(name)) {}
        tjs_error FuncCall(tjs_uint32, const tjs_char *member, tjs_uint32 *, tTJSVariant *result, tjs_int n, tTJSVariant **p, iTJSDispatch2 *) override {
            if(member) return TJS_E_MEMBERNOTFOUND;
            count(_name + types(n, p) + " = void, STANDS IN");
            if(result) result->Clear();
            return TJS_S_OK;
        }
        tjs_error PropGet(tjs_uint32, const tjs_char *member, tjs_uint32 *, tTJSVariant *result, iTJSDispatch2 *) override {
            if(member) return TJS_E_MEMBERNOTFOUND;
            count(_name + " got = void, STANDS IN");
            if(result) result->Clear();
            return TJS_S_OK;
        }
    };
    // "missing" of the classes of the device: (whether it is set, name, value)
    static tjs_error missing(tTJSVariant *result, tjs_int n, tTJSVariant **p, iTJSDispatch2 *objthis) {
        if(result) *result = static_cast<tjs_int>(0);
        if(n < 3 || ttstr(*p[1]).StartsWith(TJS_W("__")) || ttstr(*p[1]) == TJS_W("onUpdate")) return TJS_S_OK; // the window and the device ask for those by themselves
        tTJSVariant kind(TJS_W("?"));
        if(objthis) objthis->ClassInstanceInfo(TJS_CII_GET, 0, &kind);
        const int number = numberOf(ttstr(*p[1]).AsStdString()); // watched() counts what is read or called
        const std::string name = number ? "item " + std::to_string(number) : ttstr(kind).AsStdString() + "." + ttstr(*p[1]).AsStdString();
        if(p[0]->operator bool()) {
            tTJSVariant value;
            if(iTJSDispatch2 *o = p[2]->AsObjectNoAddRef()) o->PropGet(0, nullptr, nullptr, &value, o);
            count(name + " set to " + type(value) + ", UNKNOWN");
            if(number) ++asks()[static_cast<size_t>(number)].sets;
            return TJS_S_OK; // kept as a member that does nothing
        }
        if(!number) count(name + " looked for, UNKNOWN");
        if(!lax()) return TJS_S_OK;
        auto *nothing = new Nothing(name);
        tTJSVariant value(nothing, nothing);
        nothing->Release();
        if(iTJSDispatch2 *o = p[2]->AsObjectNoAddRef()) o->PropSet(0, nullptr, nullptr, &value, o);
        if(result) *result = static_cast<tjs_int>(1);
        return TJS_S_OK;
    }
    // What a script says of a transition: which of the usual words it gives, their types, and the way if it is one of the known ones
    static void transition(const tTJSVariant &options) {
        if(!on() || options.Type() != tvtObject || !options.AsObjectNoAddRef()) return;
        std::string s;
        for(const tjs_char *key : { TJS_W("name"), TJS_W("method"), TJS_W("time"), TJS_W("rule"), TJS_W("vague"), TJS_W("from"), TJS_W("stay"), TJS_W("children") }) {
            tTJSVariant v;
            if(TJS_FAILED(options.AsObjectNoAddRef()->PropGet(TJS_MEMBERMUSTEXIST, key, nullptr, &v, options.AsObjectNoAddRef()))) continue;
            s += " " + ttstr(key).AsStdString() + ":" + type(v);
            if(v.Type() == tvtString)
                for(const char *known : { "crossfade", "universal", "scroll", "wave", "mosaic", "turn", "rotatezoom", "rotatevanish", "rotateswap", "ripple" })
                    if(ttstr(v).AsStdString() == known) s += std::string("=") + known;
        }
        count("transition with" + (s.empty() ? std::string(" none of the usual words") : s));
    }
    // Whether the script has it all the same: what a class of the script is asked for first is looked for in its object, and then here.
    static bool elsewhere(const tjs_char *name) {
        iTJSDispatch2 *global = TVPGetScriptDispatch();
        if(!global) return false;
        tTJSVariant v;
        quiet() = true;
        const bool there = TJS_SUCCEEDED(global->PropGet(TJS_MEMBERMUSTEXIST | TJS_IGNOREPROP, name, nullptr, &v, global));
        quiet() = false;
        global->Release();
        return there;
    }
    // From TJSNameMissed. Static members of the classes for figures, and classes of the device. True when that is all there is to tell.
    static bool missed(const tjs_char *name, iTJSDispatch2 *object) {
        if(quiet()) return false;
        static std::map<iTJSDispatch2 *, std::string> classes;
        if(classes.empty()) {
            quiet() = true;
            if(iTJSDispatch2 *global = TVPGetScriptDispatch()) {
                tTJSVariant m;
                if(TJS_SUCCEEDED(global->PropGet(0, TJS_W("Motion"), nullptr, &m, global)) && m.Type() == tvtObject && m.AsObjectNoAddRef()) {
                    iTJSDispatch2 *motion = m.AsObjectNoAddRef();
                    classes[motion] = "Motion";
                    for(const tjs_char *c : { TJS_W("Player"), TJS_W("EmotePlayer"), TJS_W("ResourceManager"), TJS_W("SeparateLayerAdaptor") }) {
                        tTJSVariant v;
                        if(TJS_SUCCEEDED(motion->PropGet(0, c, nullptr, &v, motion)) && v.Type() == tvtObject && v.AsObjectNoAddRef()) classes[v.AsObjectNoAddRef()] = "Motion." + ttstr(c).AsStdString();
                    }
                }
                global->Release();
            }
            quiet() = false;
        }
        if(const auto it = classes.find(object); it != classes.end()) {
            count(it->second + "." + ttstr(name).AsStdString() + " looked for, UNKNOWN");
            return false;
        }
        // names of classes: D3D and a capital letter
        if(name[0] == 'D' && name[1] == '3' && name[2] == 'D' && (!name[3] || (name[3] >= 'A' && name[3] <= 'Z')) && !elsewhere(name)) count(ttstr(name).AsStdString() + " looked for, UNKNOWN");
        return false;
    }
};
