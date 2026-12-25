//
// iOS platform implementation for KrKr2 engine
// Adapted from macOS platform.mm
//
#include <string>
#include <filesystem>
#include <vector>
#include <algorithm>
#include <sstream>
#include <CoreFoundation/CoreFoundation.h>
#include <mach/task.h>
#include <mach/vm_statistics.h>
#include <mach/mach_host.h>
#include <mach/mach_init.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/time.h>
#include <sys/sysctl.h>

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

#include <spdlog/spdlog.h>

#include "StorageImpl.h"
#include "EventIntf.h"
#include "Platform.h"
#include "SysInitImpl.h"
#include "krkr_egl_context.h"
#include "tjsString.h"
#include <chrono>
#include <cstdio>

// ---- File operations (POSIX compatible, reused from macOS) ----

bool TVPDeleteFile(const std::string &filename) {
    return remove(filename.c_str()) == 0; // folders, too: Storages.removeDirectory comes here
}

bool TVPRenameFile(const std::string &from, const std::string &to) {
    tjs_int ret = rename(from.c_str(), to.c_str());
    return !ret;
}

bool TVPCreateFolders(const ttstr &folder);

static bool _TVPCreateFolders(const ttstr &folder) {
    if(folder.IsEmpty())
        return true;

    if(TVPCheckExistentLocalFolder(folder))
        return true;

    const tjs_char *p = folder.c_str();
    tjs_int i = folder.GetLen() - 1;

    if(p[i] == TJS_W(':'))
        return true;

    while(i >= 0 && (p[i] == TJS_W('/') || p[i] == TJS_W('\\')))
        i--;

    if(i >= 0 && p[i] == TJS_W(':'))
        return true;

    for(; i >= 0; i--) {
        if(p[i] == TJS_W(':') || p[i] == TJS_W('/') || p[i] == TJS_W('\\'))
            break;
    }

    ttstr parent(p, i + 1);
    if(!TVPCreateFolders(parent))
        return false;

    std::error_code error;
    std::filesystem::create_directory(folder.AsStdString(), error);
    return !error;
}

bool TVPCreateFolders(const ttstr &folder) {
    if(folder.IsEmpty())
        return true;

    const tjs_char *p = folder.c_str();
    tjs_int i = folder.GetLen() - 1;

    if(p[i] == TJS_W(':'))
        return true;

    if(p[i] == TJS_W('/') || p[i] == TJS_W('\\'))
        i--;

    return _TVPCreateFolders(ttstr(p, i + 1));
}

// ---- Path functions (iOS sandbox) ----

std::vector<std::string> TVPGetDriverPath() {
    std::vector<std::string> result;
    NSArray *paths = NSSearchPathForDirectoriesInDomains(
        NSDocumentDirectory, NSUserDomainMask, YES);
    if (paths.count > 0) {
        result.emplace_back([paths[0] UTF8String]);
    }
    return result;
}

std::string TVPGetDefaultFileDir() {
    // iOS: return the app bundle resource path
    NSString *path = [[NSBundle mainBundle] resourcePath];
    return path ? std::string([path UTF8String]) : "";
}

std::vector<std::string> TVPGetAppStoragePath() {
    std::vector<std::string> ret;
    NSArray *paths = NSSearchPathForDirectoriesInDomains(
        NSDocumentDirectory, NSUserDomainMask, YES);
    if (paths.count > 0) {
        ret.emplace_back([paths[0] UTF8String]);
    }
    return ret;
}

// ---- Memory info (Mach API, shared between macOS and iOS) ----

void TVPGetMemoryInfo(TVPMemoryInfo &m) {
    m.MemTotal = 0;
    m.MemFree = 0;
    m.SwapTotal = 0;
    m.SwapFree = 0;
    m.VirtualTotal = 0;
    m.VirtualUsed = 0;

    // Total physical memory
    int mib[2];
    int64_t total_memory;
    size_t length = sizeof(total_memory);

    mib[0] = CTL_HW;
    mib[1] = HW_MEMSIZE;
    if (sysctl(mib, 2, &total_memory, &length, nullptr, 0) == 0) {
        m.MemTotal = total_memory / 1024; // KB
    }

    // Memory statistics
    vm_size_t page_size;
    vm_statistics64_data_t vm_stats;
    mach_port_t mach_port = mach_host_self();
    mach_msg_type_number_t count = sizeof(vm_stats) / sizeof(natural_t);

    if (host_page_size(mach_port, &page_size) == KERN_SUCCESS &&
        host_statistics64(mach_port, HOST_VM_INFO, (host_info64_t)&vm_stats, &count) == KERN_SUCCESS) {
        int64_t free_memory = (vm_stats.free_count + vm_stats.inactive_count) * page_size;
        m.MemFree = free_memory / 1024; // KB
    }

    // iOS does not have swap, set to 0
    m.SwapTotal = 0;
    m.SwapFree = 0;

    // Virtual memory info from task
    struct task_basic_info_64 info{};
    mach_msg_type_number_t info_count = TASK_BASIC_INFO_64_COUNT;

    if (task_info(mach_task_self(), TASK_BASIC_INFO_64, (task_info_t)&info, &info_count) == KERN_SUCCESS) {
        m.VirtualTotal = info.virtual_size / 1024; // KB
        m.VirtualUsed = info.resident_size / 1024;  // KB
    }
}

tjs_int TVPGetSelfUsedMemory() {
    mach_task_basic_info info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;

    kern_return_t kr = task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                                (task_info_t)&info, &count);
    if (kr != KERN_SUCCESS) {
        return -1;
    }

    // Return resident memory size in MB
    return info.resident_size / (1024 * 1024);
}

tjs_int TVPGetSystemFreeMemory() {
    vm_statistics64_data_t vm_stats;
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    kern_return_t kern_return = host_statistics64(mach_host_self(),
                                                HOST_VM_INFO64,
                                                (host_info64_t)&vm_stats,
                                                &count);

    if (kern_return != KERN_SUCCESS) {
        return -1;
    }

    vm_size_t page_size;
    host_page_size(mach_host_self(), &page_size);

    // Free + inactive memory
    int64_t free_memory = ((int64_t)vm_stats.free_count + vm_stats.inactive_count) * page_size;

    // Return in MB
    return (tjs_int)(free_memory / (1024 * 1024));
}

// ---- UI dialogs (UIKit) ----

// Helper: find the topmost view controller for presenting alerts.
static UIViewController *TVPFindTopViewController() {
    UIWindow *window = nil;
    for (UIWindowScene *scene in UIApplication.sharedApplication.connectedScenes) {
        if (scene.activationState == UISceneActivationStateForegroundActive) {
            for (UIWindow *w in scene.windows) {
                if (w.isKeyWindow) {
                    window = w;
                    break;
                }
            }
        }
        if (window) break;
    }
    UIViewController *rootVC = window.rootViewController;
    while (rootVC.presentedViewController) {
        rootVC = rootVC.presentedViewController;
    }
    return rootVC;
}

int TVPShowSimpleMessageBox(const ttstr &text, const ttstr &caption,
                            const std::vector<ttstr> &vecButtons) {
    __block int selectedIndex = -1;

    std::string utf8Text = text.AsStdString();
    std::string utf8Caption = caption.AsStdString();
    // Copy button labels for use in the block
    std::vector<std::string> utf8Buttons;
    utf8Buttons.reserve(vecButtons.size());
    for (const auto &btn : vecButtons) {
        utf8Buttons.emplace_back(btn.AsStdString());
    }

    // Block that creates and presents the alert.
    auto showAlert = ^{
        UIAlertController *alert = [UIAlertController
            alertControllerWithTitle:[NSString stringWithUTF8String:utf8Caption.c_str()]
            message:[NSString stringWithUTF8String:utf8Text.c_str()]
            preferredStyle:UIAlertControllerStyleAlert];

        // When called on the main thread we use a run-loop based wait
        // instead of a semaphore to avoid deadlocking.
        __block BOOL dismissed = NO;

        for (int i = 0; i < (int)utf8Buttons.size(); i++) {
            const std::string &label = utf8Buttons[i];
            [alert addAction:[UIAlertAction
                actionWithTitle:[NSString stringWithUTF8String:label.c_str()]
                style:UIAlertActionStyleDefault
                handler:^(UIAlertAction *action) {
                    selectedIndex = i;
                    dismissed = YES;
                }]];
        }

        UIViewController *rootVC = TVPFindTopViewController();
        if (rootVC) {
            [rootVC presentViewController:alert animated:YES completion:nil];
            // Spin the run loop until the user dismisses the alert.
            // This keeps the UI responsive and avoids the semaphore deadlock.
            while (!dismissed) {
                [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
                                         beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
            }
        } else {
            // No VC available — just log and return immediately
            spdlog::warn("TVPShowSimpleMessageBox: no root view controller available, cannot present alert");
            selectedIndex = 0;
        }
    };

    if ([NSThread isMainThread]) {
        // Already on the main thread — present directly to avoid deadlock.
        showAlert();
    } else {
        // Off the main thread — dispatch and wait via semaphore.
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        dispatch_async(dispatch_get_main_queue(), ^{
            // Wrap the alert so the semaphore is signalled after dismissal.
            __block BOOL dismissed = NO;

            UIAlertController *alert = [UIAlertController
                alertControllerWithTitle:[NSString stringWithUTF8String:utf8Caption.c_str()]
                message:[NSString stringWithUTF8String:utf8Text.c_str()]
                preferredStyle:UIAlertControllerStyleAlert];

            for (int i = 0; i < (int)utf8Buttons.size(); i++) {
                const std::string &label = utf8Buttons[i];
                [alert addAction:[UIAlertAction
                    actionWithTitle:[NSString stringWithUTF8String:label.c_str()]
                    style:UIAlertActionStyleDefault
                    handler:^(UIAlertAction *action) {
                        selectedIndex = i;
                        dispatch_semaphore_signal(sem);
                    }]];
            }

            UIViewController *rootVC = TVPFindTopViewController();
            if (rootVC) {
                [rootVC presentViewController:alert animated:YES completion:nil];
            } else {
                dispatch_semaphore_signal(sem);
            }
        });
        dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
    }

    return selectedIndex;
}

extern "C" int TVPShowSimpleMessageBox(const char *pszText, const char *pszTitle,
                            unsigned int nButton, const char **btnText) {
    std::vector<ttstr> vecButtons{};
    for(unsigned int i = 0; i < nButton; ++i) {
        vecButtons.emplace_back(btnText[i]);
    }
    return TVPShowSimpleMessageBox(pszText, pszTitle, vecButtons);
}

int TVPShowSimpleInputBox(ttstr &text, const ttstr &caption,
                          const ttstr &prompt,
                          const std::vector<ttstr> &vecButtons) {
    __block int selectedIndex = -1;
    // A copy of the text: an NSString from the field would be gone by the time
    // the run loop returns to us.
    __block std::string inputText;
    __block bool hasText = false;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);

    std::string utf8Caption = caption.AsStdString();
    std::string utf8Prompt = prompt.AsStdString();
    std::string utf8Default = text.AsStdString();

    void (^showAlert)(void) = ^{
        UIAlertController *alert = [UIAlertController
            alertControllerWithTitle:[NSString stringWithUTF8String:utf8Caption.c_str()]
            message:[NSString stringWithUTF8String:utf8Prompt.c_str()]
            preferredStyle:UIAlertControllerStyleAlert];

        [alert addTextFieldWithConfigurationHandler:^(UITextField *textField) {
            textField.text = [NSString stringWithUTF8String:utf8Default.c_str()];
        }];

        for (int i = 0; i < (int)vecButtons.size(); i++) {
            std::string utf8Button = vecButtons[i].AsStdString();
            [alert addAction:[UIAlertAction
                actionWithTitle:[NSString stringWithUTF8String:utf8Button.c_str()]
                style:UIAlertActionStyleDefault
                handler:^(UIAlertAction *action) {
                    selectedIndex = i;
                    if (const char *utf8 = alert.textFields.firstObject.text.UTF8String) {
                        inputText = utf8;
                        hasText = true;
                    }
                    dispatch_semaphore_signal(sem);
                }]];
        }

        UIWindow *window = nil;
        for (UIWindowScene *scene in UIApplication.sharedApplication.connectedScenes) {
            if (scene.activationState == UISceneActivationStateForegroundActive) {
                for (UIWindow *w in scene.windows) {
                    if (w.isKeyWindow) {
                        window = w;
                        break;
                    }
                }
            }
            if (window) break;
        }

        UIViewController *rootVC = window.rootViewController;
        while (rootVC.presentedViewController) {
            rootVC = rootVC.presentedViewController;
        }

        if (rootVC) {
            [rootVC presentViewController:alert animated:YES completion:nil];
        } else {
            dispatch_semaphore_signal(sem);
        }
    };

    if ([NSThread isMainThread]) {
        // Waiting for the semaphore alone would block the alert itself.
        showAlert();
        while (dispatch_semaphore_wait(sem, DISPATCH_TIME_NOW) != 0) {
            [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
                                     beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
        }
    } else {
        dispatch_async(dispatch_get_main_queue(), showAlert);
        dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
    }

    if (hasText) {
        text = ttstr(inputText.c_str());
    }
    return selectedIndex;
}

// ---- Misc functions ----

void TVPRelinquishCPU() {
    sched_yield();
}

void TVPSendToOtherApp(const std::string &filename) {
    NSString *filePath = [NSString stringWithUTF8String:filename.c_str()];
    NSURL *fileURL = [NSURL fileURLWithPath:filePath];

    dispatch_async(dispatch_get_main_queue(), ^{
        UIActivityViewController *activityVC = [[UIActivityViewController alloc]
            initWithActivityItems:@[fileURL]
            applicationActivities:nil];

        UIWindow *window = nil;
        for (UIWindowScene *scene in UIApplication.sharedApplication.connectedScenes) {
            if (scene.activationState == UISceneActivationStateForegroundActive) {
                for (UIWindow *w in scene.windows) {
                    if (w.isKeyWindow) {
                        window = w;
                        break;
                    }
                }
            }
            if (window) break;
        }

        UIViewController *rootVC = window.rootViewController;
        while (rootVC.presentedViewController) {
            rootVC = rootVC.presentedViewController;
        }

        if (rootVC) {
            // Required for iPad: set popover source
            if (activityVC.popoverPresentationController) {
                activityVC.popoverPresentationController.sourceView = rootVC.view;
                activityVC.popoverPresentationController.sourceRect = CGRectMake(
                    rootVC.view.bounds.size.width / 2, rootVC.view.bounds.size.height / 2, 0, 0);
            }
            [rootVC presentViewController:activityVC animated:YES completion:nil];
        }
    });
}

bool TVPCheckStartupArg() {
    return false;
}

void TVPControlAdDialog(int, int, int) { /* pass */ }

void TVPExitApplication(int code) {
    TVPDeliverCompactEvent(TVP_COMPACT_LEVEL_MAX);
    TVPTerminated = true;
    TVPTerminateCode = code;
    // iOS: Don't call exit(). The app lifecycle is managed by the system.
    // Let Flutter handle the shutdown gracefully.
}

extern double TVPPresentMs; // for performance statistics

static bool Present(EGLDisplay display, EGLSurface surface) {
    const auto begin = std::chrono::steady_clock::now();
    const bool ok = eglSwapBuffers(display, surface);
    TVPPresentMs += std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - begin)
                        .count();
    return ok;
}

void TVPForceSwapBuffer() {
    // Only with a window of the host app, and only when something was drawn.
    auto &egl = krkr::GetEngineEGLContext();
    if(egl.HasNativeWindow() && egl.ConsumeFrameDirty() &&
       !Present(egl.GetDisplay(), egl.GetWindowSurface())) {
        egl.MarkPictureLost();
        spdlog::warn("eglSwapBuffers failed: 0x{:x}", eglGetError());
    }
}

bool TVPWriteDataToFile(const ttstr &filepath, const void *data,
                        unsigned int len) {
    // iOS may end the app at any moment: the old file stays until the new one
    // is complete.
    const std::string filename = filepath.AsStdString();
    const std::string tempname = filename + ".tmp";
    FILE *handle = fopen(tempname.c_str(), "wb");
    if(!handle)
        return false;
    bool ok = fwrite(data, 1, len, handle) == len;
    ok = fflush(handle) == 0 && ok;
    ok = fsync(fileno(handle)) == 0 && ok;
    ok = fclose(handle) == 0 && ok;
    if(ok && rename(tempname.c_str(), filename.c_str()) == 0)
        return true;
    remove(tempname.c_str());
    return false;
}

bool TVPCheckStartupPath(const std::string &path) { return true; }

std::string TVPGetCurrentLanguage() {
    CFArrayRef preferredLanguages = CFLocaleCopyPreferredLanguages();
    if (preferredLanguages == nullptr || CFArrayGetCount(preferredLanguages) == 0) {
        if (preferredLanguages) CFRelease(preferredLanguages);
        return "en_US";
    }

    auto preferredLanguage = (CFStringRef)CFArrayGetValueAtIndex(preferredLanguages, 0);
    char buffer[256];
    CFStringGetCString(preferredLanguage, buffer, sizeof(buffer), kCFStringEncodingUTF8);
    std::string localeStr(buffer);
    CFRelease(preferredLanguages);

    // Replace hyphens with underscores
    std::replace(localeStr.begin(), localeStr.end(), '-', '_');

    // Split string
    std::vector<std::string> parts;
    std::istringstream iss(localeStr);
    std::string part;
    while (std::getline(iss, part, '_')) {
        parts.push_back(part);
    }

    if (parts.empty()) {
        return "en_US";
    }

    std::string language = parts[0];

    // Find country code
    std::string country;
    for (size_t i = parts.size() - 1; i > 0; --i) {
        if (parts[i].size() == 2) {
            country = parts[i];
            break;
        }
    }

    if (country.empty() && parts.size() > 1) {
        const std::string& lastPart = parts.back();
        if (lastPart.size() == 2) {
            country = lastPart;
        }
    }

    std::transform(country.begin(), country.end(), country.begin(), ::tolower);

    if (!country.empty()) {
        return language + "_" + country;
    } else {
        return language;
    }
}

void TVPProcessInputEvents() { /* pass */ }

tjs_uint32 TVPGetSystemTickCount32() {
    tjs_uint32 uptime = 0;
    timespec on{};
    if(clock_gettime(CLOCK_MONOTONIC, &on) == 0)
        uptime = on.tv_sec * 1000 + on.tv_nsec / 1000000;
    return uptime;
}

std::string TVPGetPackageVersionString() {
    return "ios";
}

bool TVP_stat(const char *name, tTVP_stat &s) {
    struct stat t{};
    if(stat(name, &t) != 0) {
        return false;
    }

    s.st_mode = t.st_mode;
    s.st_size = t.st_size;
    s.st_atime = t.st_atimespec.tv_sec;
    s.st_mtime = t.st_mtimespec.tv_sec;
    s.st_ctime = t.st_ctimespec.tv_sec;

    return true;
}

bool TVP_stat(const tjs_char *name, tTVP_stat &s) {
    return TVP_stat(ttstr{ name }.AsStdString().c_str(), s);
}

bool TVP_utime(const char *name, time_t modtime) {
    timeval mt[2];
    mt[0].tv_sec = modtime;
    mt[0].tv_usec = 0;
    mt[1].tv_sec = modtime;
    mt[1].tv_usec = 0;
    return utimes(name, mt) == 0;
}

#include <signal.h>
#include <execinfo.h>
#include "MsgIntf.h"
#include "DebugIntf.h"

static void krkr_ios_crash_handler(int sig, siginfo_t* info, void* ctx) {
    // Logging may wait for a lock that will never be released: end the process
    // then too instead of leaving it hanging.
    signal(SIGALRM, SIG_DFL);
    alarm(3);

    char buf[256];
    snprintf(buf, sizeof(buf), "NATIVE CRASH sig=%d addr=%p", sig, info ? info->si_addr : nullptr);
    TVPAddImportantLog(ttstr(buf));
    spdlog::critical(buf);
    spdlog::default_logger()->flush();

    void* frames[32];
    int n = backtrace(frames, 32);
    char** syms = backtrace_symbols(frames, n);
    for (int i = 0; i < n && syms; i++) {
        TVPAddImportantLog(ttstr(syms[i]));
        spdlog::critical("  [{}] {}", i, syms[i]);
    }
    if (syms) {
        free(syms);
    }
    spdlog::default_logger()->flush();

    signal(sig, SIG_DFL);
    raise(sig);
}

void TVPInstallCrashHandler() {
    struct sigaction sa{};
    sa.sa_sigaction = krkr_ios_crash_handler;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, nullptr);
    sigaction(SIGABRT, &sa, nullptr);
    sigaction(SIGILL,  &sa, nullptr);
    sigaction(SIGBUS,  &sa, nullptr);
    sigaction(SIGFPE,  &sa, nullptr);
}

struct tTVPIOSCrashHandlerInstaller {
    tTVPIOSCrashHandlerInstaller() {
        TVPInstallCrashHandler();
    }
} static s_ios_crash_handler_installer;

