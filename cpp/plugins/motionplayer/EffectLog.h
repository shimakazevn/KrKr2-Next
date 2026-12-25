// What lies below an effect, in numbers: for faults that only show in a scene nobody else may look at. Off unless asked for:
//   Android: adb shell setprop debug.krkr2.effectlog 1        iOS: KRKR2_effectlog=1 in switches.txt
// Numbers only: no names, no pictures. Each line at most once in a second, for pixels are read back from the graphics card.
#pragma once
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <spdlog/spdlog.h>
#ifdef __ANDROID__
#include <android/log.h>
#endif
#include "EmoteGpuCompositor.h"
#include "visual/LayerIntf.h"
#include "visual/PerfSwitch.h"
#include "visual/LayerTrace.h"

namespace motion {
    struct EffectLog {
        static bool on() { return PERF_SWITCH("effectlog", 0) != 0; }
        template <typename... A>
        static void say(fmt::format_string<A...> how, A &&...a) {
            if(!on()) return; // whoever calls
            const std::string text = fmt::format(how, std::forward<A>(a)...);
#ifdef __ANDROID__ // there spdlog writes to a stdout that nobody reads
            __android_log_print(ANDROID_LOG_INFO, "krkr2-effect", "%s", text.c_str());
#else
            if(const auto log = spdlog::get("plugin")) log->info("{}", text);
#endif
        }
        // Small numbers in place of addresses.
        static int idOf(const void *p) {
            static std::map<const void *, int> ids;
            return p ? ids.emplace(p, static_cast<int>(ids.size()) + 1).first->second : 0;
        }
        // Calls of scripts to all players since the start, by name.
        static std::map<std::string, int> &calledEver() {
            static std::map<std::string, int> calls;
            return calls;
        }
        static bool due(const void *who, int what) {
            static std::map<std::pair<const void *, int>, int64_t> last;
            const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            const auto [it, first] = last.emplace(std::make_pair(who, what), now);
            if(!first && now - it->second < 1000) return false;
            it->second = now;
            return true;
        }
        // Pixels by their alpha (0, 1-3, 4-63, 64-254, 255), the mean colour of those from 64 on, red first, and how many of the pixels
        // that are not grey have nothing but 0 and 255 in their channels.
        static std::string pixels(const iTVPBaseBitmap *src, tTVPRect box) {
            if(!src) return "none";
            const int w = static_cast<int>(src->GetWidth()), h = static_cast<int>(src->GetHeight());
            if(!TVPIntersectRect(&box, box, tTVPRect(0, 0, w, h))) return "outside";
            tTVPBaseBitmap copy(w, h, 32); // reading src itself would leave a second copy of it in memory
            if(EmoteGpuCompositor::available()) EmoteGpuCompositor::copyPixels(&copy, box, src);
            else copy.Blt(box.left, box.top, src, box, bmCopy, 255, false);
            long long n[5] = {}, sum[3] = {}, solid = 0, pure = 0;
            for(int y = box.top; y < box.bottom; ++y) {
                const auto *row = reinterpret_cast<const uint8_t *>(copy.GetScanLine(y));
                for(int x = box.left; x < box.right; ++x) {
                    const uint8_t *p = row + x * 4;
                    ++n[p[3] == 0 ? 0 : p[3] < 4 ? 1 : p[3] < 64 ? 2 : p[3] < 255 ? 3 : 4];
                    const auto end = [](uint8_t v) { return v == 0 || v == 255; };
                    pure += end(p[0]) && end(p[1]) && end(p[2]) && !(p[0] == p[1] && p[1] == p[2]);
                    if(p[3] < 64) continue;
                    ++solid;
                    for(int c = 0; c < 3; ++c) sum[c] += p[c];
                }
            }
            char text[200];
            std::snprintf(text, sizeof text, "a0=%lld a1-3=%lld a4-63=%lld a64-254=%lld a255=%lld rgb=%lld,%lld,%lld pure=%lld", n[0], n[1], n[2], n[3], n[4],
                          solid ? sum[0] / solid : -1, solid ? sum[1] / solid : -1, solid ? sum[2] / solid : -1, pure);
            return text;
        }
        static std::string layer(tTJSNI_BaseLayer *l) {
            if(!l) return "none";
            char text[200];
            const auto &r = l->GetRect();
            std::snprintf(text, sizeof text, "id=%d type=%d opacity=%d visible=%d/%d at=%d,%d,%d,%d children=%d", idOf(l), static_cast<int>(l->GetType()),
                          static_cast<int>(l->GetOpacity()), l->GetVisible(), l->GetNodeVisible(), r.left, r.top, r.right, r.bottom, static_cast<int>(l->GetCount()));
            return text;
        }
    };
}
