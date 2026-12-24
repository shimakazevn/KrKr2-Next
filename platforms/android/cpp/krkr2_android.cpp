/**
 * @file krkr2_android.cpp
 * @brief Android JNI entry point for the krkr2 engine.
 *
 * In Flutter mode, engine_api.so is loaded by Dart FFI.
 * This .so provides Android-specific JNI initialization needed
 * by the engine runtime, including JavaVM storage for JNI calls
 * from native threads and the SurfaceTexture bridge.
 */

#include <jni.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <mutex>
#include "environ/android/KrkrJniHelper.h"
#include "../../../bridge/engine_api/src/host_lifecycle.h"

#define LOG_TAG "krkr2"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

// ---------------------------------------------------------------------------
// JavaVM global storage
// ---------------------------------------------------------------------------

static JavaVM* g_javaVM = nullptr;
static std::mutex g_jvm_mutex;

JavaVM* krkr_GetJavaVM() {
    std::lock_guard<std::mutex> lock(g_jvm_mutex);
    return g_javaVM;
}

JNIEnv* krkr_GetJNIEnv() {
    JavaVM* vm = krkr_GetJavaVM();
    if (!vm) return nullptr;

    JNIEnv* env = nullptr;
    jint status = vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (status == JNI_EDETACHED) {
        if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK) {
            LOGE("Failed to attach current thread to JVM");
            return nullptr;
        }
    }
    return env;
}

// ---------------------------------------------------------------------------
// ANativeWindow global storage for SurfaceTexture bridge
// ---------------------------------------------------------------------------

static ANativeWindow* g_native_window = nullptr;
static uint32_t g_surface_width = 0;
static uint32_t g_surface_height = 0;
static uint32_t g_surface_generation = 0;  // counts the surfaces set so far
static std::mutex g_surface_mutex;

// ---------------------------------------------------------------------------
// Global Application Context (Flutter mode)
// When running inside Flutter, KR2Activity does not exist. The Flutter plugin
// passes in an Application Context via JNI so that engine code (AndroidUtils.cpp)
// can call Context methods like getExternalFilesDirs, getFilesDir, etc.
// ---------------------------------------------------------------------------

static jobject g_app_context = nullptr;  // global ref
static std::mutex g_context_mutex;

jobject krkr_GetApplicationContext() {
    std::lock_guard<std::mutex> lock(g_context_mutex);
    return g_app_context;
}

// The surface as it is at this moment, with its size and its number, or null. The caller releases it.
ANativeWindow* krkr_AcquireSurface(uint32_t* width, uint32_t* height, uint32_t* generation) {
    std::lock_guard<std::mutex> lock(g_surface_mutex);
    *width = g_surface_width;
    *height = g_surface_height;
    *generation = g_surface_generation;
    if (g_native_window) {
        ANativeWindow_acquire(g_native_window);
    }
    return g_native_window;
}

// ---------------------------------------------------------------------------
// JNI_OnLoad
// ---------------------------------------------------------------------------

extern "C" JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void* reserved) {
    (void)reserved;

    {
        std::lock_guard<std::mutex> lock(g_jvm_mutex);
        g_javaVM = vm;
    }

    // Also set JavaVM for the KrkrJniHelper (used by AndroidUtils.cpp)
    krkr::JniHelper::setJavaVM(vm);

    LOGI("krkr2 JNI_OnLoad: JavaVM stored");
    return JNI_VERSION_1_6;
}

// ---------------------------------------------------------------------------
// JNI bridge: Flutter Kotlin plugin → C++ engine
// Sets the Android Surface (from SurfaceTexture) as the render target.
// ---------------------------------------------------------------------------

static void ReleaseWindowLocked() {
    if (g_native_window) {
        ANativeWindow_release(g_native_window);
        g_native_window = nullptr;
        g_surface_width = 0;
        g_surface_height = 0;
    }
}

// Several widgets, activities or Flutter engines can come and go in any order, and there is one engine. What draws last owns the
// screen; the others can no longer take it away.
static krkr::host::SurfaceOwner& Owner() {
    static krkr::host::SurfaceOwner owner;
    return owner;
}

// Gives the surface to the engine. The number that comes back takes it away again.
jlong krkr_SetSurface(JNIEnv* env, jobject surface, jint width, jint height) {
    if (!surface) return 0;
    return static_cast<jlong>(Owner().give([&] {
        std::lock_guard<std::mutex> lock(g_surface_mutex);
        ++g_surface_generation;
        ReleaseWindowLocked();
        g_native_window = ANativeWindow_fromSurface(env, surface);
        if (g_native_window) {
            g_surface_width = static_cast<uint32_t>(width);
            g_surface_height = static_cast<uint32_t>(height);
            LOGI("krkr_SetSurface: ANativeWindow acquired (%dx%d)", width, height);
        } else {
            LOGE("krkr_SetSurface: ANativeWindow_fromSurface failed");
        }
    }));
}

void krkr_DropSurface(jlong number) {
    const bool dropped = Owner().revoke(static_cast<uint64_t>(number), [] {
        std::lock_guard<std::mutex> lock(g_surface_mutex);
        ReleaseWindowLocked();
    });
    LOGI("krkr_DropSurface: %lld %s", static_cast<long long>(number), dropped ? "released" : "is not the owner, nothing to do");
}

// The size of the same surface, for an engine that has not taken it yet.
void krkr_ResizeSurface(jlong number, jint width, jint height) {
    if (width <= 0 || height <= 0) return;
    Owner().use(static_cast<uint64_t>(number), [&] {
        std::lock_guard<std::mutex> lock(g_surface_mutex);
        if (!g_native_window) return;
        g_surface_width = static_cast<uint32_t>(width);
        g_surface_height = static_cast<uint32_t>(height);
    });
}

extern "C" JNIEXPORT jlong JNICALL
Java_org_github_krkr2_flutter_1engine_1bridge_FlutterEngineBridgePlugin_nativeSetSurface(
    JNIEnv* env, jobject /* thiz */, jobject surface, jint width, jint height) {
    return krkr_SetSurface(env, surface, width, height);
}

extern "C" JNIEXPORT void JNICALL
Java_org_github_krkr2_flutter_1engine_1bridge_FlutterEngineBridgePlugin_nativeResizeSurface(
    JNIEnv* /* env */, jobject /* thiz */, jlong number, jint width, jint height) {
    krkr_ResizeSurface(number, width, height);
}

extern "C" JNIEXPORT void JNICALL
Java_org_github_krkr2_flutter_1engine_1bridge_FlutterEngineBridgePlugin_nativeDropSurface(
    JNIEnv* /* env */, jobject /* thiz */, jlong number) {
    krkr_DropSurface(number);
}

// ---------------------------------------------------------------------------
// JNI bridge: Flutter Kotlin plugin → C++ engine
// Passes the Android Application Context for use by engine code that
// needs a Context (storage paths, font enumeration, etc.)
// ---------------------------------------------------------------------------

void krkr_SetApplicationContext(JNIEnv* env, jobject context) {
    std::lock_guard<std::mutex> lock(g_context_mutex);

    // Release previous global ref if any
    if (g_app_context) {
        env->DeleteGlobalRef(g_app_context);
        g_app_context = nullptr;
    }

    if (context) {
        g_app_context = env->NewGlobalRef(context);
        LOGI("nativeSetApplicationContext: Application Context stored");
    } else {
        LOGW("nativeSetApplicationContext: null context passed");
    }
}

extern "C" JNIEXPORT void JNICALL
Java_org_github_krkr2_flutter_1engine_1bridge_FlutterEngineBridgePlugin_nativeSetApplicationContext(
    JNIEnv* env, jobject /* thiz */, jobject context) {
    krkr_SetApplicationContext(env, context);
}
