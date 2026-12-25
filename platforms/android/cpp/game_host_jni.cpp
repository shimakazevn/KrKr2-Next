/**
 * @file game_host_jni.cpp
 * @brief Engine access for an app that hosts a single game without Flutter
 *        (apps/maitetsu_android, EngineHost.kt). Main thread only; the frames
 *        themselves run on the engine's tick worker.
 */

#include <cstring>
#include <jni.h>

#include <string>

#include "base/impl/StorageImpl.h"
#include "engine_api.h"
#include "engine_options.h"

jlong krkr_SetSurface(JNIEnv* env, jobject surface, jint width, jint height);
void krkr_DropSurface(jlong number);
void krkr_SetApplicationContext(JNIEnv* env, jobject context);

namespace {

engine_handle_t g_engine = nullptr;

std::string ToUtf8(JNIEnv* env, jstring text) {
    const char* chars = env->GetStringUTFChars(text, nullptr);
    std::string result = chars ? chars : "";
    if (chars) env->ReleaseStringUTFChars(text, chars);
    return result;
}

void SetOption(const char* key, const char* value) {
    engine_option_t option{};
    option.key_utf8 = key;
    option.value_utf8 = value;
    engine_set_option(g_engine, &option);
}

}  // namespace

#define HOST_METHOD(type, name) \
    extern "C" JNIEXPORT type JNICALL Java_org_tvp_kirikiri2_EngineHost_##name

HOST_METHOD(jboolean, open)(JNIEnv* env, jobject, jobject context, jstring game_path,
                            jstring writable_path, jstring cache_path, jint width, jint height) {
    if (g_engine) return JNI_FALSE;
    krkr_SetApplicationContext(env, context);

    const std::string writable = ToUtf8(env, writable_path), cache = ToUtf8(env, cache_path);
    engine_create_desc_t desc{};
    desc.struct_size = sizeof(desc);
    desc.api_version = ENGINE_API_VERSION;
    desc.writable_path_utf8 = writable.c_str();
    desc.cache_path_utf8 = cache.c_str();
    if (engine_create(&desc, &g_engine) != ENGINE_RESULT_OK) return JNI_FALSE;

    SetOption(ENGINE_OPTION_RENDERER, ENGINE_RENDERER_OPENGL);
    SetOption(ENGINE_OPTION_ANGLE_BACKEND, ENGINE_ANGLE_BACKEND_GLES);
    SetOption(ENGINE_OPTION_MEMORY_PROFILE, ENGINE_MEMORY_PROFILE_AGGRESSIVE);
    SetOption(ENGINE_OPTION_MEMORY_BUDGET_MB, "0");
    SetOption(ENGINE_OPTION_MEMORY_LOG_INTERVAL_MS, "12000");
    SetOption(ENGINE_OPTION_PSB_CACHE_MB, "128");
    SetOption(ENGINE_OPTION_PSB_CACHE_ENTRIES, "1024");
    SetOption(ENGINE_OPTION_ARCHIVE_CACHE_COUNT, "20");
    SetOption(ENGINE_OPTION_AUTOPATH_CACHE_COUNT, "192");
    engine_set_surface_size(g_engine, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    engine_set_confirm_close(1);
    return engine_open_game_async(g_engine, ToUtf8(env, game_path).c_str(), nullptr) == ENGINE_RESULT_OK;
}

// Archives inside the package: container is the APK, offsets point into it.
HOST_METHOD(void, embed)(JNIEnv* env, jobject, jstring path, jstring container, jlong offset, jlong size) {
    TVPAddEmbeddedFile(ToUtf8(env, path), ToUtf8(env, container), offset, size);
}

// Texts as bytes: Java's own UTF-8 is another one for letters beyond 16 bits.
jbyteArray ToBytes(JNIEnv* env, const char* text) {
    const auto size = static_cast<jsize>(std::strlen(text));
    jbyteArray bytes = env->NewByteArray(size);
    if (bytes) env->SetByteArrayRegion(bytes, 0, size, reinterpret_cast<const jbyte*>(text));
    return bytes;
}

HOST_METHOD(jbyteArray, patches)(JNIEnv* env, jobject, jstring command, jbyteArray argument) {
    std::string given(static_cast<size_t>(env->GetArrayLength(argument)), '\0');
    env->GetByteArrayRegion(argument, 0, static_cast<jsize>(given.size()), reinterpret_cast<jbyte*>(given.data()));
    std::string out(1 << 16, '\0');
    return engine_patches(ToUtf8(env, command).c_str(), given.c_str(), out.data(), out.size()) == ENGINE_RESULT_OK ? ToBytes(env, out.c_str()) : ToBytes(env, "{}");
}

HOST_METHOD(jbyteArray, mountPatches)(JNIEnv* env, jobject) {
    char cache[4096] = "";
    engine_mount_patches(cache, sizeof cache);
    return ToBytes(env, cache);
}

HOST_METHOD(jint, startupState)(JNIEnv*, jobject) {
    uint32_t state = ENGINE_STARTUP_STATE_IDLE;
    engine_get_startup_state(g_engine, &state);
    return static_cast<jint>(state);
}

HOST_METHOD(jboolean, tick)(JNIEnv*, jobject, jint delta_ms) {
    return engine_tick(g_engine, static_cast<uint32_t>(delta_ms)) == ENGINE_RESULT_OK;
}

HOST_METHOD(jboolean, frameRendered)(JNIEnv*, jobject) {
    uint32_t rendered = 0;
    return engine_get_frame_rendered_flag(g_engine, &rendered) == ENGINE_RESULT_OK && rendered;
}

HOST_METHOD(void, setFrameRate)(JNIEnv*, jobject, jint frames_per_second) {
    const std::string value = std::to_string(frames_per_second);
    engine_option_t option{};
    option.key_utf8 = ENGINE_OPTION_DISPLAY_FPS;
    option.value_utf8 = value.c_str();
    engine_set_option(g_engine, &option);
}

HOST_METHOD(void, setPaused)(JNIEnv*, jobject, jboolean paused) {
    if (paused) {
        engine_pause(g_engine);
        // The worker silences the game with its next tick.
        engine_tick(g_engine, 16);
    } else {
        engine_resume(g_engine);
    }
}

HOST_METHOD(jlong, setSurface)(JNIEnv* env, jobject, jobject surface, jint width, jint height) {
    const jlong number = krkr_SetSurface(env, surface, width, height);
    if (surface && g_engine) {
        engine_set_surface_size(g_engine, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    }
    return number;
}

HOST_METHOD(void, dropSurface)(JNIEnv*, jobject, jlong number) {
    krkr_DropSurface(number);
}

HOST_METHOD(void, input)(JNIEnv*, jobject, jint type, jint pointer, jfloat x, jfloat y, jfloat dx,
                         jfloat dy, jlong time_micros) {
    engine_input_event_t event{};
    event.struct_size = sizeof(event);
    event.type = static_cast<uint32_t>(type);
    event.timestamp_micros = static_cast<uint64_t>(time_micros);
    event.x = x;
    event.y = y;
    event.delta_x = dx;
    event.delta_y = dy;
    event.pointer_id = pointer;
    engine_send_input(g_engine, &event);
}

HOST_METHOD(void, setGamepad)(JNIEnv* env, jobject, jint id, jint buttons, jfloatArray axes) {
    if (!axes || env->GetArrayLength(axes) < 6) return;
    float values[6];
    env->GetFloatArrayRegion(axes, 0, 6, values);
    engine_set_gamepad(id, static_cast<uint32_t>(buttons), values);
}

HOST_METHOD(void, removeGamepad)(JNIEnv*, jobject, jint id) { engine_remove_gamepad(id); }

HOST_METHOD(void, releaseGamepads)(JNIEnv*, jobject) { engine_release_gamepads(); }

HOST_METHOD(void, setGamepadButtons)(JNIEnv* env, jobject, jintArray codes) {
    if (!codes || env->GetArrayLength(codes) < 12) return;
    jint values[12];
    env->GetIntArrayRegion(codes, 0, 12, values);
    engine_set_gamepad_buttons(values);
}

HOST_METHOD(jboolean, takeGamepadMenu)(JNIEnv*, jobject) {
    uint32_t asked = 0;
    return engine_take_gamepad_menu(&asked) == ENGINE_RESULT_OK && asked;
}

HOST_METHOD(jboolean, takeCloseRequest)(JNIEnv*, jobject) {
    uint32_t asked = 0;
    return engine_take_close_request(&asked) == ENGINE_RESULT_OK && asked;
}

// Bytes of UTF-8: NewStringUTF wants another encoding
HOST_METHOD(jbyteArray, takeSavedPicture)(JNIEnv* env, jobject) {
    char path[4096];
    if (engine_take_saved_picture(path, sizeof path) != ENGINE_RESULT_OK || !path[0]) return nullptr;
    const auto size = static_cast<jsize>(std::strlen(path));
    jbyteArray bytes = env->NewByteArray(size);
    if (bytes) env->SetByteArrayRegion(bytes, 0, size, reinterpret_cast<const jbyte*>(path));
    return bytes;
}

HOST_METHOD(void, confirmClose)(JNIEnv*, jobject) {
    engine_confirm_close();
}

HOST_METHOD(jstring, lastError)(JNIEnv* env, jobject) {
    const char* error = engine_get_last_error(g_engine);
    return env->NewStringUTF(error ? error : "");
}
