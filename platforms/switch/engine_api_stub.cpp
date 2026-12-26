// Shell-test stub for the first Switch device build.
//
// This is NOT the game engine. It implements only the engine_api calls used
// by platforms/switch/main.cpp so Hieu can test the native shell on real
// hardware before the KRKR_SWITCH engine/EGL/dependency work lands:
// docked 1920x1080 vs handheld 1280x720 surface, GLES presentation,
// Joy-Con/Pro Controller, touch/mouse/keyboard, sleep/wake lifecycle and
// SD log creation. The screen draws simple scissor bars: background colour
// changes with docked state, a white frame marks the full surface, a green
// bar follows pointer X, and coloured blocks show A/B/X/Y presses.

#include <GLES2/gl2.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "engine_api.h"

struct engine_handle_s {
    uint32_t width = 1280;
    uint32_t height = 720;
    uint32_t startup_state = ENGINE_STARTUP_STATE_IDLE;
    bool paused = false;
    double pointer_x = 0.5;
    double pointer_y = 0.5;
    bool pointer_down = false;
    uint32_t buttons = 0;
    std::array<float, 6> axes{};
    uint64_t frames = 0;
    std::string last_error;
};

namespace {
engine_handle_s* g_engine = nullptr;

void draw_rect(int x, int y, int w, int h, float r, float g, float b) {
    if (!g_engine || w <= 0 || h <= 0) return;
    glEnable(GL_SCISSOR_TEST);
    glScissor(std::max(0, x), std::max(0, y), w, h);
    glClearColor(r, g, b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
}
}  // namespace

extern "C" {

engine_result_t engine_get_runtime_api_version(uint32_t* out_api_version) {
    if (!out_api_version) return ENGINE_RESULT_INVALID_ARGUMENT;
    *out_api_version = ENGINE_API_VERSION;
    return ENGINE_RESULT_OK;
}

engine_result_t engine_create(const engine_create_desc_t* desc,
                              engine_handle_t* out_handle) {
    if (!desc || !out_handle) return ENGINE_RESULT_INVALID_ARGUMENT;
    auto* engine = new engine_handle_s();
    g_engine = engine;
    *out_handle = engine;
    std::printf("switch shell stub: engine_create writable=%s cache=%s\n",
                desc->writable_path_utf8 ? desc->writable_path_utf8 : "(null)",
                desc->cache_path_utf8 ? desc->cache_path_utf8 : "(null)");
    return ENGINE_RESULT_OK;
}

engine_result_t engine_destroy(engine_handle_t handle) {
    if (g_engine == handle) g_engine = nullptr;
    delete handle;
    return ENGINE_RESULT_OK;
}

engine_result_t engine_open_game(engine_handle_t handle,
                                 const char* game_root_path_utf8,
                                 const char* startup_script_utf8) {
    (void)startup_script_utf8;
    if (!handle || !game_root_path_utf8) return ENGINE_RESULT_INVALID_ARGUMENT;
    handle->startup_state = ENGINE_STARTUP_STATE_SUCCEEDED;
    std::printf("switch shell stub: open_game path=%s (stub, DAT not read)\n",
                game_root_path_utf8);
    return ENGINE_RESULT_OK;
}

engine_result_t engine_open_game_async(engine_handle_t handle,
                                       const char* game_root_path_utf8,
                                       const char* startup_script_utf8) {
    return engine_open_game(handle, game_root_path_utf8, startup_script_utf8);
}

engine_result_t engine_get_startup_state(engine_handle_t handle,
                                         uint32_t* out_state) {
    if (!handle || !out_state) return ENGINE_RESULT_INVALID_ARGUMENT;
    *out_state = handle->startup_state;
    return ENGINE_RESULT_OK;
}

engine_result_t engine_drain_startup_logs(engine_handle_t handle,
                                          char* out_buffer,
                                          uint32_t buffer_size,
                                          uint32_t* out_bytes_written) {
    if (!handle || !out_buffer || buffer_size == 0 || !out_bytes_written) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    const char* text = "switch shell stub startup ok\n";
    const uint32_t n = std::min<uint32_t>(buffer_size - 1, std::strlen(text));
    std::memcpy(out_buffer, text, n);
    out_buffer[n] = '\0';
    *out_bytes_written = n;
    return ENGINE_RESULT_OK;
}

engine_result_t engine_tick(engine_handle_t handle, uint32_t delta_ms) {
    (void)delta_ms;
    if (!handle) return ENGINE_RESULT_INVALID_ARGUMENT;
    if (handle->paused) return ENGINE_RESULT_OK;
    ++handle->frames;

    const int w = static_cast<int>(handle->width);
    const int h = static_cast<int>(handle->height);
    const bool docked = w >= 1920;
    const float pulse = 0.08f + 0.04f * std::sin(static_cast<float>(handle->frames) * 0.03f);

    glViewport(0, 0, w, h);
    glDisable(GL_SCISSOR_TEST);
    if (docked) glClearColor(0.02f, 0.10f + pulse, 0.28f, 1.0f);
    else glClearColor(0.16f + pulse, 0.05f, 0.24f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

    // Full-surface frame: proves 1080p docked / 720p handheld edges.
    const int border = std::max(6, h / 90);
    draw_rect(0, 0, w, border, 1, 1, 1);
    draw_rect(0, h - border, w, border, 1, 1, 1);
    draw_rect(0, 0, border, h, 1, 1, 1);
    draw_rect(w - border, 0, border, h, 1, 1, 1);

    // Pointer bar and crosshair.
    const int px = static_cast<int>(std::clamp(handle->pointer_x, 0.0, 1.0) * w);
    const int py = static_cast<int>((1.0 - std::clamp(handle->pointer_y, 0.0, 1.0)) * h);
    draw_rect(0, h / 8, px, std::max(10, h / 36), 0.1f, 0.95f, 0.35f);
    draw_rect(px - 3, 0, 6, h, handle->pointer_down ? 1.0f : 0.4f, 0.9f, 0.2f);
    draw_rect(0, py - 3, w, 6, 0.2f, 0.75f, 1.0f);

    // Stick position block.
    const int sx = static_cast<int>((std::clamp(handle->axes[0], -1.0f, 1.0f) * 0.5f + 0.5f) * w);
    const int sy = static_cast<int>((std::clamp(handle->axes[1], -1.0f, 1.0f) * 0.5f + 0.5f) * h);
    const int box = std::max(28, h / 18);
    draw_rect(sx - box / 2, sy - box / 2, box, box, 1.0f, 0.55f, 0.05f);

    // A/B/X/Y blocks, bottom area. XInput bits: A 0x1000 B 0x2000 X 0x4000 Y 0x8000.
    const int bw = w / 10;
    const int bh = h / 10;
    const int by = h / 12;
    draw_rect(w / 10 + bw * 0, by, bw - 12, bh, (handle->buttons & 0x1000) ? 0.1f : 0.25f,
              (handle->buttons & 0x1000) ? 1.0f : 0.35f, 0.2f);
    draw_rect(w / 10 + bw * 1, by, bw - 12, bh, (handle->buttons & 0x2000) ? 1.0f : 0.35f,
              0.15f, 0.15f);
    draw_rect(w / 10 + bw * 2, by, bw - 12, bh, 0.15f, 0.35f,
              (handle->buttons & 0x4000) ? 1.0f : 0.35f);
    draw_rect(w / 10 + bw * 3, by, bw - 12, bh, (handle->buttons & 0x8000) ? 1.0f : 0.35f,
              (handle->buttons & 0x8000) ? 0.9f : 0.3f, 0.1f);

    return ENGINE_RESULT_OK;
}

engine_result_t engine_pause(engine_handle_t handle) {
    if (!handle) return ENGINE_RESULT_INVALID_ARGUMENT;
    handle->paused = true;
    return ENGINE_RESULT_OK;
}

engine_result_t engine_resume(engine_handle_t handle) {
    if (!handle) return ENGINE_RESULT_INVALID_ARGUMENT;
    handle->paused = false;
    return ENGINE_RESULT_OK;
}

engine_result_t engine_set_option(engine_handle_t handle,
                                  const engine_option_t* option) {
    if (!handle || !option) return ENGINE_RESULT_INVALID_ARGUMENT;
    std::printf("switch shell stub: option %s=%s\n",
                option->key_utf8 ? option->key_utf8 : "(null)",
                option->value_utf8 ? option->value_utf8 : "(null)");
    return ENGINE_RESULT_OK;
}

engine_result_t engine_set_surface_size(engine_handle_t handle,
                                        uint32_t width, uint32_t height) {
    if (!handle || width == 0 || height == 0) return ENGINE_RESULT_INVALID_ARGUMENT;
    handle->width = width;
    handle->height = height;
    std::printf("switch shell stub: surface %ux%u\n", width, height);
    return ENGINE_RESULT_OK;
}

engine_result_t engine_send_input(engine_handle_t handle,
                                  const engine_input_event_t* event) {
    if (!handle || !event) return ENGINE_RESULT_INVALID_ARGUMENT;
    if (event->type == ENGINE_INPUT_EVENT_POINTER_DOWN ||
        event->type == ENGINE_INPUT_EVENT_POINTER_MOVE ||
        event->type == ENGINE_INPUT_EVENT_POINTER_UP) {
        handle->pointer_x = handle->width ? event->x / handle->width : 0.5;
        handle->pointer_y = handle->height ? event->y / handle->height : 0.5;
        handle->pointer_down = event->type != ENGINE_INPUT_EVENT_POINTER_UP;
    }
    std::printf("switch shell stub: input type=%u x=%.1f y=%.1f key=%d\n",
                event->type, event->x, event->y, event->key_code);
    return ENGINE_RESULT_OK;
}

engine_result_t engine_set_gamepad(int32_t id, uint32_t buttons,
                                   const float axes[6]) {
    (void)id;
    if (!g_engine || !axes) return ENGINE_RESULT_INVALID_ARGUMENT;
    g_engine->buttons = buttons;
    for (int i = 0; i < 6; ++i) g_engine->axes[i] = axes[i];
    return ENGINE_RESULT_OK;
}

engine_result_t engine_remove_gamepad(int32_t id) {
    (void)id;
    if (g_engine) {
        g_engine->buttons = 0;
        g_engine->axes.fill(0.0f);
    }
    return ENGINE_RESULT_OK;
}

engine_result_t engine_release_gamepads(void) {
    if (g_engine) {
        g_engine->buttons = 0;
        g_engine->axes.fill(0.0f);
    }
    return ENGINE_RESULT_OK;
}

engine_result_t engine_patches(const char*, const char*, char* out, size_t size) {
    static const char answer[] = "{\"error\":\"\",\"open\":\"/test\"}";
    if (!out || size < sizeof(answer)) return ENGINE_RESULT_INVALID_ARGUMENT;
    std::memcpy(out, answer, sizeof(answer));
    return ENGINE_RESULT_OK;
}

engine_result_t engine_mount_patches(char* out, size_t size) {
    if (!out || !size) return ENGINE_RESULT_INVALID_ARGUMENT;
    out[0] = 0;
    return ENGINE_RESULT_OK;
}

engine_result_t engine_get_frame_rendered_flag(engine_handle_t, uint32_t* out_flag) {
    if (!out_flag) return ENGINE_RESULT_INVALID_ARGUMENT;
    *out_flag = 1;
    return ENGINE_RESULT_OK;
}

const char* engine_get_last_error(engine_handle_t handle) {
    return handle ? handle->last_error.c_str() : "invalid handle";
}

}  // extern "C"
