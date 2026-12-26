// Nintendo Switch platform layer (libnx).
//
// The shell (platforms/switch/main.cpp) owns the SDL/EGL window, input and
// presentation. This file only supplies the engine's platform services:
// memory figures, folders/stat on SD, message-box logging, language and
// CPU relinquish. DAT/patch/save live under sdmc:/Maitetsu/.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <switch.h>

#include "Platform.h"
#include "StorageImpl.h"
#include "EventIntf.h"
#include "SysInitImpl.h"

namespace {
uint64_t switch_info(InfoType type) {
    uint64_t value = 0;
    if(R_SUCCEEDED(svcGetInfo(&value, type, INVALID_HANDLE, 0)))
        return value;
    return 0;
}
void log_message(const char *caption, const char *text) {
    std::printf("[switch] %s: %s\n", caption ? caption : "",
                text ? text : "");
    std::error_code ec;
    std::filesystem::create_directories("sdmc:/Maitetsu", ec);
    if(FILE *f = std::fopen("sdmc:/Maitetsu/switch.log", "a")) {
        std::fprintf(f, "[message] %s: %s\n", caption ? caption : "",
                     text ? text : "");
        std::fclose(f);
    }
}
} // namespace

void TVPGetMemoryInfo(TVPMemoryInfo &m) {
    uint64_t total = switch_info(InfoType_TotalMemorySize);
    uint64_t used = switch_info(InfoType_UsedMemorySize);
    if(total == 0)
        total = 4ull * 1024 * 1024 * 1024;
    m.MemTotal = static_cast<unsigned long>(total / 1024);
    m.MemFree = static_cast<unsigned long>(
        (total > used ? total - used : 0) / 1024);
    m.SwapTotal = 0;
    m.SwapFree = 0;
    m.VirtualTotal = m.MemTotal;
    m.VirtualUsed = static_cast<unsigned long>(used / 1024);
}

tjs_int TVPGetSystemFreeMemory() {
    TVPMemoryInfo m{};
    TVPGetMemoryInfo(m);
    return static_cast<tjs_int>(m.MemFree / 1024);
}

tjs_int TVPGetSelfUsedMemory() {
    uint64_t used = switch_info(InfoType_UsedMemorySize);
    return static_cast<tjs_int>(used / (1024 * 1024));
}

void TVPRelinquishCPU() { svcSleepThread(0); }

bool TVP_utime(const char *name, time_t modtime) {
    // libnx SD filesystem timestamp update is best-effort for save metadata.
    (void)name;
    (void)modtime;
    return true;
}

void TVPExitApplication(int code) {
    TVPDeliverCompactEvent(TVP_COMPACT_LEVEL_MAX);
    TVPTerminated = true;
    TVPTerminateCode = code;
    // engine_api sets this: the shell ends the program, not the engine.
    if(TVPHostSuppressProcessExit)
        return;
    std::exit(code);
}

bool TVPWriteDataToFile(const ttstr &filepath, const void *data,
                        unsigned int len) {
    FILE *handle = std::fopen(filepath.AsStdString().c_str(), "wb");
    if(!handle)
        return false;
    const bool written = std::fwrite(data, 1, len, handle) == len;
    return std::fclose(handle) == 0 && written;
}

std::string TVPGetPackageVersionString() { return "switch"; }

bool TVPCheckStartupPath(const std::string &path) {
    (void)path;
    return true;
}

void TVPControlAdDialog(int, int, int) {}

void TVPForceSwapBuffer() {
    // The Switch shell swaps after engine_tick(); the engine must not swap
    // the SDL/EGL default framebuffer a second time here.
}

std::string TVPGetCurrentLanguage() {
    // Locale XML is optional and falls back to built-in English strings.
    // Keep deterministic until a real setGetLanguageCode mapping is wired
    // into the shell settings.
    return "en_us";
}

int TVPShowSimpleMessageBox(const ttstr &text, const ttstr &caption,
                            const std::vector<ttstr> &vecButtons) {
    (void)vecButtons;
    log_message(caption.AsStdString().c_str(), text.AsStdString().c_str());
    return 0;
}

extern "C" int TVPShowSimpleMessageBox(const char *pszText,
                                       const char *pszTitle,
                                       unsigned int nButton,
                                       const char **btnText) {
    (void)nButton;
    (void)btnText;
    log_message(pszTitle, pszText);
    return 0;
}

int TVPShowSimpleInputBox(ttstr &text, const ttstr &caption,
                          const ttstr &prompt,
                          const std::vector<ttstr> &vecButtons) {
    (void)text;
    (void)vecButtons;
    log_message(caption.AsStdString().c_str(), prompt.AsStdString().c_str());
    return 0;
}

bool TVPCreateFolders(const ttstr &folder);

static bool _TVPCreateFolders(const ttstr &folder) {
    if(folder.IsEmpty())
        return true;
    if(TVPCheckExistentLocalFolder(folder))
        return true;
    const tjs_char *p = folder.c_str();
    tjs_int i = folder.GetLen() - 1;
    if(i >= 0 && p[i] == TJS_W(':'))
        return true;
    while(i >= 0 && (p[i] == TJS_W('/') || p[i] == TJS_W('\\')))
        --i;
    if(i >= 0 && p[i] == TJS_W(':'))
        return true;
    for(; i >= 0; --i) {
        if(p[i] == TJS_W(':') || p[i] == TJS_W('/') || p[i] == TJS_W('\\'))
            break;
    }
    ttstr parent(p, i + 1);
    if(!TVPCreateFolders(parent))
        return false;
    std::error_code ec;
    std::filesystem::create_directory(folder.AsStdString(), ec);
    return !ec;
}

bool TVPCreateFolders(const ttstr &folder) {
    if(folder.IsEmpty())
        return true;
    const tjs_char *p = folder.c_str();
    tjs_int i = folder.GetLen() - 1;
    if(i >= 0 && p[i] == TJS_W(':'))
        return true;
    if(i >= 0 && (p[i] == TJS_W('/') || p[i] == TJS_W('\\')))
        --i;
    return _TVPCreateFolders(ttstr(p, i + 1));
}

bool TVP_stat(const char *name, tTVP_stat &s) {
    struct stat t {};
    if(stat(name, &t) != 0)
        return false;
    s.st_mode = static_cast<uint16_t>(t.st_mode);
    s.st_size = static_cast<uint64_t>(t.st_size);
    s.st_atime = static_cast<uint64_t>(t.st_atim.tv_sec);
    s.st_mtime = static_cast<uint64_t>(t.st_mtim.tv_sec);
    s.st_ctime = static_cast<uint64_t>(t.st_ctim.tv_sec);
    return true;
}

bool TVP_stat(const tjs_char *name, tTVP_stat &s) {
    return TVP_stat(ttstr{name}.AsStdString().c_str(), s);
}

tjs_uint32 TVPGetSystemTickCount32() {
    return static_cast<tjs_uint32>(armGetSystemTick() /
                                   armGetSystemTickFreq() * 1000);
}
