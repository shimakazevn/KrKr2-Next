// Tells Android how long a frame may take and how long it really took
// (Performance Hint API, Android 13+), so that the system picks CPU clocks that
// are just high enough. Without it the clocks stay near their minimum: the
// engine thread sleeps many times per frame while waiting for the GPU driver and
// therefore looks idle to the governor.
#pragma once

#if defined(__ANDROID__)

#include <dirent.h>
#include <dlfcn.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace krkr {

// To be created and used on the thread that runs the frames.
class PerformanceHint {
 public:
  PerformanceHint() = default;
  PerformanceHint(const PerformanceHint&) = delete;
  PerformanceHint& operator=(const PerformanceHint&) = delete;
  ~PerformanceHint() { Close(); }

  // Reports one finished frame. target_ns is the time a frame may take.
  void Report(int64_t target_ns, int64_t actual_ns) {
    if (failed_ || target_ns <= 0 || actual_ns <= 0) return;
    // The driver starts its threads with the first frames.
    if (!session_ && ++frames_ < kWarmUpFrames) return;
    if (!session_ && !Open(target_ns)) {
      failed_ = true;
      return;
    }
    if (target_ns != target_ns_) {
      update_target_(session_, target_ns);
      target_ns_ = target_ns;
    }
    report_(session_, actual_ns);
  }

  // Announces that the next frames need much more work than the last ones (the
  // player touched the screen). The clocks then rise before that work instead of
  // after it; in quiet scenes they stay low.
  void Boost() {
    if (!session_) return;
    if (increase_ && increase_(session_, true, true, "touch") == 0) return;
    report_(session_, target_ns_ * 2);
  }

  void Close() {
    if (session_) close_(session_);
    session_ = nullptr;
    frames_ = 0;
  }

 private:
  static constexpr int kWarmUpFrames = 60;

  template <typename T>
  static bool Load(void* library, const char* name, T& function) {
    function = reinterpret_cast<T>(dlsym(library, name));
    return function != nullptr;
  }

  // The frame thread and the threads of the GPU driver it waits for.
  static std::vector<int32_t> Threads() {
    std::vector<int32_t> threads{static_cast<int32_t>(gettid())};
    if (DIR* dir = opendir("/proc/self/task")) {
      while (const dirent* entry = readdir(dir)) {
        const int tid = std::atoi(entry->d_name);
        if (tid <= 0 || tid == threads.front()) continue;
        char path[64], name[32] = {};
        std::snprintf(path, sizeof(path), "/proc/self/task/%d/comm", tid);
        if (FILE* file = std::fopen(path, "r")) {
          if (!std::fgets(name, sizeof(name), file)) name[0] = '\0';
          std::fclose(file);
        }
        if (!std::strncmp(name, "mali-cmar", 9)) threads.push_back(tid);
      }
      closedir(dir);
    }
    return threads;
  }

  bool Open(int64_t target_ns) {
    void* library = dlopen("libandroid.so", RTLD_NOW);
    void* (*get_manager)() = nullptr;
    void* (*create)(void*, const int32_t*, size_t, int64_t) = nullptr;
    if (!library || !Load(library, "APerformanceHint_getManager", get_manager) ||
        !Load(library, "APerformanceHint_createSession", create) ||
        !Load(library, "APerformanceHint_updateTargetWorkDuration",
              update_target_) ||
        !Load(library, "APerformanceHint_reportActualWorkDuration", report_) ||
        !Load(library, "APerformanceHint_closeSession", close_)) {
      return false;  // older Android
    }
    Load(library, "APerformanceHint_notifyWorkloadIncrease", increase_);
    void* manager = get_manager();
    if (!manager) return false;
    const std::vector<int32_t> threads = Threads();
    session_ = create(manager, threads.data(), threads.size(), target_ns);
    if (!session_) {
      const int32_t self = static_cast<int32_t>(gettid());
      session_ = create(manager, &self, 1, target_ns);
    }
    target_ns_ = target_ns;
    return session_ != nullptr;
  }

  void* session_ = nullptr;
  int64_t target_ns_ = 0;
  int frames_ = 0;
  bool failed_ = false;
  int (*update_target_)(void*, int64_t) = nullptr;
  int (*report_)(void*, int64_t) = nullptr;
  void (*close_)(void*) = nullptr;
  int (*increase_)(void*, bool, bool, const char*) = nullptr;  // Android 16
};

}  // namespace krkr

#endif  // __ANDROID__
