// EffectLog.h: what scripts do with the layers that a figure was drawn on, and which plugins they ask for in vain. Numbers and names of
// functions only. Off unless the effect log is on. Not for a release.
#pragma once
#include <functional>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include "PerfSwitch.h"
#include "tjsString.h"
#include "D3DTrace.h"

namespace TJS { extern void (*TJSNameMissed)(const tjs_char *, iTJSDispatch2 *); extern void (*TJSNameFound)(const tjs_char *); extern void (*TJSCallMissed)(const tjs_char *, iTJSDispatch2 *, bool, tjs_int, tTJSVariant **); }

struct LayerTrace {
    static bool on() { return PERF_SWITCH("effectlog", 0) != 0; }
    static std::map<const void *, int> &marks() { static std::map<const void *, int> m; return m; } // layer: 1 a figure, 2 a copy of it, ...
    static std::map<std::string, int> &uses() { static std::map<std::string, int> u; return u; }
    static std::set<std::string> &missing() { static std::set<std::string> m; return m; }
    static void mark(const void *layer) { if(on()) marks()[layer] = 1; }
    // L has MainImage and GetType(). src is a layer or a picture.
    template <typename L>
    static int of(const L *layer) { const auto it = marks().find(layer); return it != marks().end() ? it->second : 0; }
    template <typename L, typename B>
    static int ofPicture(const L *, const B *picture) {
        for(const auto &m : marks())
            if(static_cast<const L *>(m.first)->MainImage == picture) return m.second;
        return 0;
    }
    template <typename L>
    static void from(const L *dst, int src, const char *what) {
        if(!src) return;
        int &d = marks()[dst];
        if(!d || d > src + 1) d = dst == nullptr ? 0 : src + 1;
        if(uses().size() < 200) ++uses()[std::string(what) + ":" + std::to_string(src) + ">" + std::to_string(d) + ",type" + std::to_string(static_cast<int>(dst->GetType()))];
    }
    template <typename L>
    static void self(const L *layer, const char *what) {
        if(marks().empty()) return;
        if(const int m = of(layer); m && uses().size() < 200) ++uses()[std::string(what) + ":" + std::to_string(m)];
    }
    // the mark of the layer or of one that lies in it: piledCopy() takes those along
    template <typename L>
    static int above(L *layer) {
        if(const int m = of(layer)) return m;
        for(const auto &m : marks())
            for(auto *p = const_cast<L *>(static_cast<const L *>(m.first))->GetParent(); p; p = p->GetParent())
                if(p == layer) return m.second;
        return 0;
    }
    // how much of the picture, in hundredths of its width and height; alpha of the colour
    template <typename L>
    static void area(const L *layer, const char *what, int w, int h, int alpha) {
        if(marks().empty()) return;
        const int m = of(layer);
        if(!m || uses().size() >= 200 || !layer->MainImage) return;
        const int W = static_cast<int>(layer->MainImage->GetWidth()), H = static_cast<int>(layer->MainImage->GetHeight());
        ++uses()[std::string(what) + ":" + std::to_string(m) + "," + std::to_string(W ? w * 100 / W : 0) + "%x" + std::to_string(H ? h * 100 / H : 0) + "%" + (alpha < 0 ? "" : ",alpha" + std::to_string(alpha))];
    }
    // A layer without its place: kind, opacity, whether it shows, its size in hundredths of the screen, and how its alpha lies:
    // how many hundredths of the middle, of the rim and of the corners are covered (- without a picture)
    template <typename L>
    static std::string kind(L *l, int W, int H, bool pixels) {
        std::string s = std::to_string(static_cast<int>(l->GetType())) + "/" + std::to_string(l->GetOpacity()) + "/" + (l->GetVisible() ? "v" : "h") + "/" +
            std::to_string(l->GetRect().get_width() * 100 / W) + "x" + std::to_string(l->GetRect().get_height() * 100 / H);
        if(!l->GetHasImage()) return s + "/-";
        if(!pixels) return s + "/+";
        const int w = static_cast<int>(l->GetImageWidth()), h = static_cast<int>(l->GetImageHeight());
        int n[3] = {}, on[3] = {};
        for(int y = 0; y < 8; ++y)
            for(int x = 0; x < 8; ++x) {
                const int dx = x < 4 ? 3 - x : x - 4, dy = y < 4 ? 3 - y : y - 4, k = dx >= 2 && dy >= 2 ? 2 : dx >= 2 || dy >= 2 ? 1 : 0;
                ++n[k], on[k] += l->GetMaskPixel((2 * x + 1) * w / 16, (2 * y + 1) * h / 16) > 127;
            }
        return s + "/" + std::to_string(on[0] * 100 / n[0]) + "," + std::to_string(on[1] * 100 / n[1]) + "," + std::to_string(on[2] * 100 / n[2]);
    }
    // For each copy of a figure: itself, the layers it lies in, and on each floor the pictures that lie before it.
    template <typename L>
    static std::string trees(int W, int H, bool pixels) {
        std::string s;
        for(const auto &m : marks()) {
            if(m.second < 2) continue;
            auto *l = const_cast<L *>(static_cast<const L *>(m.first));
            s += " {" + std::to_string(m.second) + ":" + kind(l, W, H, false) + (l->GetNodeVisible() ? " shows" : " hidden");
            for(int floor = 0; l->GetParent() && floor < 12; ++floor, l = l->GetParent()) {
                auto *p = l->GetParent();
                int before = 0, told = 0;
                std::string some;
                for(unsigned i = l->GetOrderIndex() + 1; i < p->GetCount(); ++i) {
                    auto *q = p->GetChildren(static_cast<int>(i));
                    if(!q || !q->GetVisible()) continue;
                    ++before;
                    if(told < 5) some += (told++ ? " " : "") + kind(q, W, H, pixels) + (of(q) ? "*" : "") + (q->GetCount() ? "+" + std::to_string(q->GetCount()) : "");
                }
                s += " <" + std::to_string(before) + (some.empty() ? "" : "[" + some + "]") + " in " + kind(p, W, H, false);
            }
            s += "}";
        }
        return s.empty() ? " -" : s;
    }
    static void call(const char *what) { if(on() && uses().size() < 200) ++uses()[std::string("plugin.") + what]; } // whatever the layer
    // Names of the interface for Direct3D, E-mote and films that a script looks for and does not find. Only such names, nothing of the game.
    static std::map<std::string, int> &absent() { static std::map<std::string, int> m; return m; }
    static void listen() {
        if(on() == (TJS::TJSNameMissed != nullptr)) return;
        TJS::TJSCallMissed = !on() ? nullptr : +[](const tjs_char *name, iTJSDispatch2 *object, bool wanted, tjs_int n, tTJSVariant **p) { if(!D3DTrace::watched(name, object, true, wanted, n, p)) D3DTrace::missed(name, object); };
        TJS::TJSNameFound = !on() ? nullptr : +[](const tjs_char *name) {
            const std::string s = TJS::ttstr(name).AsStdString();
            for(const char *family : { "ExtraEmoteTarget", "ExtraEmoteValue", "EmoteVariable", "DrawDeviceD3D", "D3DFail" })
                if(s.compare(0, std::strlen(family), family) == 0) { ++absent()[std::string("FOUND.") + family]; return; }
        };
        TJS::TJSNameMissed = !on() ? nullptr : +[](const tjs_char *name, iTJSDispatch2 *on) {
            if(D3DTrace::watched(name, on, false, true, 0, nullptr) || D3DTrace::missed(name, on)) return;
            std::string s = TJS::ttstr(name).AsStdString();
            // Families that scripts number or name by themselves are told as one, with how many there are.
            for(const char *family : { "ExtraEmoteTarget", "ExtraEmoteValue" })
                if(s.compare(0, std::strlen(family), family) == 0) {
                    static std::map<std::string, std::set<size_t>> members;
                    auto &m = members[family]; m.insert(std::hash<std::string>{}(s)); ++absent()[std::string(family) + "*"]; absent()[std::string(family) + "*.names"] = static_cast<int>(m.size()); return;
                }
            for(const char *part : { "D3D", "d3d", "DrawDevice", "drawDevice", "Emote", "emote", "AlphaMovie", "SeparateLayer" })
                if(s.find(part) != std::string::npos && absent().size() < 80) { ++absent()[s]; return; }
        };
    }
    static void gone(const void *layer) { if(!marks().empty()) marks().erase(layer); }
};
