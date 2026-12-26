// A file is either the old one or the new one, never a part of it: written under another name first, and only what is whole takes its place. For desktops and
// the Switch; Android and iOS do the same in their own Platform files, where the system has more ways to refuse.
#pragma once
#include <cstdio>
#include <string>
#include <unistd.h>

inline bool WriteWholeFile(const std::string &name, const void *data, size_t size) {
    const std::string part = name + ".tmp";
    FILE *f = std::fopen(part.c_str(), "wb");
    if(!f) return false;
    bool good = std::fwrite(data, 1, size, f) == size;
    good = std::fflush(f) == 0 && good;
    good = fsync(fileno(f)) == 0 && good;
    good = std::fclose(f) == 0 && good;
    if(good && std::rename(part.c_str(), name.c_str()) == 0) return true;
#if defined(KRKR_SWITCH)
    // Its card gives no name a second time. The new file is whole by now.
    if(good && std::remove(name.c_str()) == 0 && std::rename(part.c_str(), name.c_str()) == 0) return true;
#endif
    std::remove(part.c_str());
    return false;
}
