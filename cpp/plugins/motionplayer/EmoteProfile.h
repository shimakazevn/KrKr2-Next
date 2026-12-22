//
// EmoteProfile.h — opt-in timing for the E-mote renderer.
//
// Enable on device with:  adb shell setprop debug.krkr2.emoteprof 1
// (read once at process start). Prints one summary line per second to logcat
// under the "krkr2-emoteprof" tag. Costs a single branch when disabled.
//
#pragma once

#include <chrono>
#ifdef __ANDROID__
#include <android/log.h>
#include <sys/system_properties.h>
#endif

namespace motion {

    class EmoteProfile {
    public:
        enum Section { Collect, Composite, Draw, SectionCount };

        static bool enabled() {
#ifdef __ANDROID__
            static const bool on = [] {
                char v[PROP_VALUE_MAX] = {};
                return __system_property_get("debug.krkr2.emoteprof", v) > 0 && v[0] == '1';
            }();
            return on;
#else
            return false;
#endif
        }

        class Scope {
        public:
            explicit Scope(Section s) : _section(s), _on(enabled()) {
                if(_on) _t0 = Clock::now();
            }
            ~Scope() {
                if(_on) add(_section, std::chrono::duration<double, std::milli>(Clock::now() - _t0).count());
            }
            Scope(const Scope &) = delete;
            Scope &operator=(const Scope &) = delete;

        private:
            Section _section;
            bool _on;
            std::chrono::steady_clock::time_point _t0;
        };

    private:
        using Clock = std::chrono::steady_clock;

        static void add(Section s, double ms) {
            static double total[SectionCount] = {};
            static double peak[SectionCount] = {};
            static int count[SectionCount] = {};
            static Clock::time_point last = Clock::now();
            total[s] += ms;
            if(ms > peak[s]) peak[s] = ms;
            ++count[s];
            const auto now = Clock::now();
            const double span = std::chrono::duration<double>(now - last).count();
            if(span < 1.0) return;
            last = now;
#ifdef __ANDROID__
            auto avg = [&](int i) { return count[i] ? total[i] / count[i] : 0.0; };
            __android_log_print(ANDROID_LOG_INFO, "krkr2-emoteprof",
                "%.1fs | collect n=%d avg=%.2f max=%.2f | composite n=%d avg=%.2f max=%.2f | "
                "draw n=%d avg=%.2f max=%.2f | busy=%.0f%%",
                span, count[Collect], avg(Collect), peak[Collect],
                count[Composite], avg(Composite), peak[Composite],
                count[Draw], avg(Draw), peak[Draw],
                total[Draw] / (span * 10.0));
#endif
            for(int i = 0; i < SectionCount; ++i) {
                total[i] = peak[i] = 0.0;
                count[i] = 0;
            }
        }
    };

} // namespace motion
