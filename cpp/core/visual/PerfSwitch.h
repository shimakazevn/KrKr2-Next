// Turns an optimisation off, to measure or to look for a fault.
//   Android:          adb shell setprop debug.krkr2.<name> 0      (also while it runs)
//   iOS and desktops: the environment variable KRKR2_<name>=0     (read at the start, e.g. in the scheme of Xcode)
#pragma once
#include <cstdlib>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif

inline int PerfSwitch(const char *property, const char *variable, int def, int &cached, unsigned &calls) {
#ifdef __ANDROID__
    (void)variable;
    if(calls++ % 256 == 0) {
        char v[PROP_VALUE_MAX] = "";
        cached = __system_property_get(property, v) > 0 ? atoi(v) : def;
    }
#else
    (void)property;
    if(calls == 0) {
        calls = 1;
        const char *v = getenv(variable);
        cached = v ? atoi(v) : def;
    }
#endif
    return cached;
}
#define PERF_SWITCH(name, def)                                                 \
    ([] {                                                                      \
        static int cached = def;                                               \
        static unsigned calls = 0;                                             \
        return PerfSwitch("debug.krkr2." name, "KRKR2_" name, def, cached,     \
                          calls);                                              \
    }())
