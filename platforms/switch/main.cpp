// Maitetsu Nintendo Switch homebrew shell.
//
// Ownership: Muse implements the Switch port directly. Claude Code is not
// used for this platform.
//
// The shell owns the SDL2/libnx window, EGL/GLES context, Joy-Con/Pro
// Controller/touch input, docked vs handheld surface size, lifecycle and SD
// paths, then drives the existing engine_api C ABI. The KRKR_SWITCH engine
// backend adopts this current SDL/Mesa context and renders to its default
// framebuffer, and shows the window itself when there is a new picture.
//
// Target decided by Hieu: docked 1920x1080 from v1, handheld native
// 1280x720, stock clocks as the baseline.

#include <GLES2/gl2.h>
#include <SDL2/SDL.h>
#include <switch.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <sys/types.h>

#include "engine_api.h"
#include "engine_options.h"

namespace {

// Without "sdmc:": the card is what a path belongs to that names no device, and the engine takes only paths that begin with a slash for
// whole ones.
constexpr const char* kRoot = "/Maitetsu";
constexpr const char* kGamePath = "/Maitetsu/MaitetsuLastRun.dat";
constexpr const char* kSavePath = "/Maitetsu/save";
constexpr const char* kCachePath = "/Maitetsu/cache";
constexpr const char* kLogPath = "/Maitetsu/switch.log";
constexpr const char* kLogBefore = "/Maitetsu/switch.previous.log";
constexpr int kAppVersion = 1;

FILE* g_log = nullptr;

void log_line(const char* fmt, ...) {
    char buffer[2048];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    std::printf("%s\n", buffer);
    std::fflush(stdout);
}

// What the engine says goes to stdout: into the same file. The log of the time before is kept.
void open_log() {
    std::remove(kLogBefore);
    std::rename(kLogPath, kLogBefore);
    g_log = std::freopen(kLogPath, "w", stdout);
}

// The box of the system for errors, over whatever is on the screen. Also written to the log.
void tell(const char* what, const std::string& more) {
    log_line("%s | %s", what, more.c_str());
    ErrorApplicationConfig box;
    if (R_SUCCEEDED(errorApplicationCreate(&box, what, more.c_str()))) errorApplicationShow(&box);
}

// A text in an answer of the engine. Only for texts without quotes in them, as its own words are.
std::string text_in(const std::string& json, const char* key) {
    const std::string look = std::string("\"") + key + "\":\"";
    const size_t at = json.find(look);
    if (at == std::string::npos) return {};
    const size_t from = at + look.size(), to = json.find('"', from);
    return to == std::string::npos ? std::string() : json.substr(from, to - from);
}

std::string ask_engine(const char* command, const std::string& given) {
    std::vector<char> answer(1 << 16);
    if (engine_patches(command, given.c_str(), answer.data(), answer.size()) != ENGINE_RESULT_OK) return {};
    return answer.data();
}

// The game out of the data file with the patches beside it. False when it cannot be started; the user has been told why then.
bool open_game(engine_handle_t engine) {
    const std::string found = ask_engine("console", std::string(kGamePath) + "\n" + kRoot + "\n" + std::to_string(kAppVersion));
    const std::string error = text_in(found, "error");
    if (found.empty() || !error.empty()) {
        if (error == "missing") {
            tell("The game data is missing.", "Copy MaitetsuLastRun.dat into the folder Maitetsu on the SD card:\n\nsdmc:/Maitetsu/MaitetsuLastRun.dat\n\nPatches (patch3.xp3, patch.xp3, patch.dat) go beside it.");
        } else if (error == "damaged" || error == "not a game") {
            tell("The game data cannot be read.", "sdmc:/Maitetsu/MaitetsuLastRun.dat is not whole or not the right file. Copy it again. A card with FAT32 cannot hold files above 4 GB: use exFAT.");
        } else {
            tell("The SD card cannot be written to.", "The folder sdmc:/Maitetsu is needed for the saves and the log. Reason: " + (error.empty() ? std::string("no answer") : error));
        }
        return false;
    }
    log_line("patches: %s", found.c_str());
    ask_engine("starting", "");
    char cache[512]{};
    if (engine_mount_patches(cache, sizeof(cache)) != ENGINE_RESULT_OK) {
        tell("The game data could not be opened.", "Details are in sdmc:/Maitetsu/switch.log");
        return false;
    }
    // On this thread: the graphics context of the window belongs to it, and the engine draws with that one.
    const std::string path = text_in(found, "open");
    const engine_result_t result = engine_open_game(engine, path.c_str(), nullptr);
    if (result != ENGINE_RESULT_OK) {
        const char* why = engine_get_last_error(engine);
        tell("The game did not start.", std::string(why ? why : "unknown") + "\n\nDetails are in sdmc:/Maitetsu/switch.log");
        return false;
    }
    ask_engine("running", "");
    return true;
}

bool ensure_dir(const char* path) {
    if (mkdir(path, 0777) == 0 || errno == EEXIST) return true;
    log_line("mkdir failed: %s errno=%d", path, errno);
    return false;
}

struct SurfaceSize {
    int width;
    int height;
    bool docked;
};

SurfaceSize desired_surface() {
    const bool docked = appletGetOperationMode() == AppletOperationMode_Console;
    return docked ? SurfaceSize{1920, 1080, true} : SurfaceSize{1280, 720, false};
}

void set_option(engine_handle_t engine, const char* key, const char* value) {
    engine_option_t option{};
    option.key_utf8 = key;
    option.value_utf8 = value;
    const engine_result_t result = engine_set_option(engine, &option);
    if (result != ENGINE_RESULT_OK) {
        log_line("engine_set_option %s=%s failed: %d", key, value, result);
    }
}

uint32_t xinput_buttons(SDL_GameController* pad) {
    // Bits are the XInput layout documented by engine_set_gamepad and
    // cpp/core/environ/Gamepads.h.
    uint32_t buttons = 0;
    auto down = [&](SDL_GameControllerButton button) {
        return pad && SDL_GameControllerGetButton(pad, button) != 0;
    };
    if (down(SDL_CONTROLLER_BUTTON_DPAD_UP)) buttons |= 0x0001;
    if (down(SDL_CONTROLLER_BUTTON_DPAD_DOWN)) buttons |= 0x0002;
    if (down(SDL_CONTROLLER_BUTTON_DPAD_LEFT)) buttons |= 0x0004;
    if (down(SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) buttons |= 0x0008;
    if (down(SDL_CONTROLLER_BUTTON_START)) buttons |= 0x0010;  // Plus
    if (down(SDL_CONTROLLER_BUTTON_BACK)) buttons |= 0x0020;   // Minus
    if (down(SDL_CONTROLLER_BUTTON_LEFTSTICK)) buttons |= 0x0040;
    if (down(SDL_CONTROLLER_BUTTON_RIGHTSTICK)) buttons |= 0x0080;
    if (down(SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) buttons |= 0x0100;
    if (down(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) buttons |= 0x0200;
    if (down(SDL_CONTROLLER_BUTTON_A)) buttons |= 0x1000;
    if (down(SDL_CONTROLLER_BUTTON_B)) buttons |= 0x2000;
    if (down(SDL_CONTROLLER_BUTTON_X)) buttons |= 0x4000;
    if (down(SDL_CONTROLLER_BUTTON_Y)) buttons |= 0x8000;
    return buttons;
}

float axis_norm(Sint16 value) {
    return std::clamp(static_cast<float>(value) / 32767.0f, -1.0f, 1.0f);
}

float trigger_norm(Sint16 value) {
    return std::clamp(static_cast<float>(value) / 32767.0f, 0.0f, 1.0f);
}

void send_pad(SDL_GameController* pad, int32_t id) {
    std::array<float, 6> axes{};
    if (pad) {
        axes[0] = axis_norm(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX));
        axes[1] = -axis_norm(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY));
        axes[2] = axis_norm(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTX));
        axes[3] = -axis_norm(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTY));
        axes[4] = trigger_norm(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT));
        axes[5] = trigger_norm(SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT));
    }
    engine_set_gamepad(id, xinput_buttons(pad), axes.data());
}

void send_pointer(engine_handle_t engine, uint32_t type, double x, double y,
                  int32_t pointer_id, int32_t button = 0) {
    engine_input_event_t event{};
    event.struct_size = sizeof(event);
    event.type = type;
    event.timestamp_micros = static_cast<uint64_t>(SDL_GetTicks64()) * 1000ull;
    event.x = x;
    event.y = y;
    event.pointer_id = pointer_id;
    event.button = button;
    engine_send_input(engine, &event);
}

int32_t windows_vk_from_sdl(SDL_Keycode key) {
    switch (key) {
        case SDLK_RETURN: return 0x0D;
        case SDLK_ESCAPE: return 0x1B;
        case SDLK_SPACE: return 0x20;
        case SDLK_LEFT: return 0x25;
        case SDLK_UP: return 0x26;
        case SDLK_RIGHT: return 0x27;
        case SDLK_DOWN: return 0x28;
        case SDLK_LCTRL:
        case SDLK_RCTRL: return 0x11;
        case SDLK_LSHIFT:
        case SDLK_RSHIFT: return 0x10;
        case SDLK_F1: return 0x70;
        case SDLK_F2: return 0x71;
        case SDLK_F3: return 0x72;
        case SDLK_F4: return 0x73;
        case SDLK_F5: return 0x74;
        case SDLK_F6: return 0x75;
        case SDLK_F7: return 0x76;
        case SDLK_F8: return 0x77;
        case SDLK_F9: return 0x78;
        case SDLK_F10: return 0x79;
        case SDLK_F11: return 0x7A;
        case SDLK_F12: return 0x7B;
        default: return 0;
    }
}

void send_key(engine_handle_t engine, uint32_t type, SDL_Keycode key) {
    const int32_t vk = windows_vk_from_sdl(key);
    if (!vk) return;
    engine_input_event_t event{};
    event.struct_size = sizeof(event);
    event.type = type;
    event.timestamp_micros = static_cast<uint64_t>(SDL_GetTicks64()) * 1000ull;
    event.key_code = vk;
    engine_send_input(engine, &event);
}

}  // namespace

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    romfsInit();
    ensure_dir(kRoot);
    open_log();
    log_line("Maitetsu Switch shell start");
    ensure_dir(kSavePath);
    ensure_dir(kCachePath);

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) != 0) {
        log_line("SDL_Init failed: %s", SDL_GetError());
        if (g_log) std::fclose(g_log);
        romfsExit();
        return 1;
    }

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    SurfaceSize surface = desired_surface();
    SDL_Window* window = SDL_CreateWindow(
        "Maitetsu", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        surface.width, surface.height,
        SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!window) {
        log_line("SDL_CreateWindow failed: %s", SDL_GetError());
        SDL_Quit();
        if (g_log) std::fclose(g_log);
        romfsExit();
        return 1;
    }

    SDL_GLContext gl = SDL_GL_CreateContext(window);
    if (!gl) {
        log_line("SDL_GL_CreateContext failed: %s", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        if (g_log) std::fclose(g_log);
        romfsExit();
        return 1;
    }
    SDL_GL_MakeCurrent(window, gl);
    SDL_GL_SetSwapInterval(1);
    log_line("surface %dx%d docked=%d", surface.width, surface.height, surface.docked ? 1 : 0);

    engine_create_desc_t desc{};
    desc.struct_size = sizeof(desc);
    desc.api_version = ENGINE_API_VERSION;
    desc.writable_path_utf8 = kSavePath;
    desc.cache_path_utf8 = kCachePath;

    engine_handle_t engine = nullptr;
    engine_result_t result = engine_create(&desc, &engine);
    if (result != ENGINE_RESULT_OK || !engine) {
        log_line("engine_create failed: %d", result);
        SDL_GL_DeleteContext(gl);
        SDL_DestroyWindow(window);
        SDL_Quit();
        if (g_log) std::fclose(g_log);
        romfsExit();
        return 1;
    }

    set_option(engine, ENGINE_OPTION_RENDERER, ENGINE_RENDERER_OPENGL);
    // No limit of its own: the screen gives the pace. With 60 every other frame would come a moment too early and be left out.
    set_option(engine, ENGINE_OPTION_FPS_LIMIT, "0");
    set_option(engine, ENGINE_OPTION_DISPLAY_FPS, "60");
    set_option(engine, ENGINE_OPTION_MEMORY_PROFILE, ENGINE_MEMORY_PROFILE_BALANCED);
    engine_set_surface_size(engine, static_cast<uint32_t>(surface.width),
                            static_cast<uint32_t>(surface.height));

    const AppletType kind = appletGetAppletType();
    if (kind != AppletType_Application && kind != AppletType_SystemApplication) {
        tell("Not enough memory in this mode.", "Started from the album, a program only gets a small part of the memory. Hold R while starting an installed game to open the homebrew menu, and start Maitetsu from there.");
    }

    // Black while the game loads, not what the memory held
    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    SDL_GL_SwapWindow(window);
    bool running = open_game(engine);

    SDL_GameController* pad = nullptr;
    int32_t pad_id = 0;
    for (int i = 0; i < SDL_NumJoysticks(); ++i) {
        if (SDL_IsGameController(i)) {
            pad = SDL_GameControllerOpen(i);
            if (pad) {
                pad_id = i;
                log_line("game controller opened: %s", SDL_GameControllerName(pad));
                break;
            }
        }
    }

    uint64_t last_ticks = SDL_GetTicks64();

    while (running && appletMainLoop()) {
        const SurfaceSize wanted = desired_surface();
        if (wanted.width != surface.width || wanted.height != surface.height) {
            surface = wanted;
            SDL_SetWindowSize(window, surface.width, surface.height);
            engine_set_surface_size(engine, static_cast<uint32_t>(surface.width),
                                    static_cast<uint32_t>(surface.height));
            log_line("surface changed %dx%d docked=%d", surface.width, surface.height,
                     surface.docked ? 1 : 0);
        }

        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            switch (event.type) {
                case SDL_QUIT:
                    running = false;
                    break;
                case SDL_APP_WILLENTERBACKGROUND:
                    engine_release_gamepads();
                    engine_pause(engine);
                    break;
                case SDL_APP_DIDENTERFOREGROUND:
                    engine_resume(engine);
                    break;
                case SDL_CONTROLLERDEVICEADDED:
                    if (!pad && SDL_IsGameController(event.cdevice.which)) {
                        pad = SDL_GameControllerOpen(event.cdevice.which);
                        pad_id = event.cdevice.which;
                        if (pad) log_line("game controller added: %s", SDL_GameControllerName(pad));
                    }
                    break;
                case SDL_CONTROLLERDEVICEREMOVED:
                    if (pad && event.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad))) {
                        engine_remove_gamepad(pad_id);
                        SDL_GameControllerClose(pad);
                        pad = nullptr;
                    }
                    break;
                case SDL_FINGERDOWN:
                    send_pointer(engine, ENGINE_INPUT_EVENT_POINTER_DOWN,
                                 event.tfinger.x * surface.width,
                                 event.tfinger.y * surface.height,
                                 static_cast<int32_t>(event.tfinger.fingerId));
                    break;
                case SDL_FINGERMOTION:
                    send_pointer(engine, ENGINE_INPUT_EVENT_POINTER_MOVE,
                                 event.tfinger.x * surface.width,
                                 event.tfinger.y * surface.height,
                                 static_cast<int32_t>(event.tfinger.fingerId));
                    break;
                case SDL_FINGERUP:
                    send_pointer(engine, ENGINE_INPUT_EVENT_POINTER_UP,
                                 event.tfinger.x * surface.width,
                                 event.tfinger.y * surface.height,
                                 static_cast<int32_t>(event.tfinger.fingerId));
                    break;
                case SDL_MOUSEBUTTONDOWN:
                    send_pointer(engine, ENGINE_INPUT_EVENT_POINTER_DOWN,
                                 event.button.x, event.button.y, 0, event.button.button);
                    break;
                case SDL_MOUSEMOTION:
                    if (event.motion.state) {
                        send_pointer(engine, ENGINE_INPUT_EVENT_POINTER_MOVE,
                                     event.motion.x, event.motion.y, 0);
                    }
                    break;
                case SDL_MOUSEBUTTONUP:
                    send_pointer(engine, ENGINE_INPUT_EVENT_POINTER_UP,
                                 event.button.x, event.button.y, 0, event.button.button);
                    break;
                case SDL_MOUSEWHEEL: {
                    engine_input_event_t wheel{};
                    wheel.struct_size = sizeof(wheel);
                    wheel.type = ENGINE_INPUT_EVENT_POINTER_SCROLL;
                    wheel.timestamp_micros = static_cast<uint64_t>(SDL_GetTicks64()) * 1000ull;
                    wheel.delta_x = event.wheel.x;
                    wheel.delta_y = event.wheel.y;
                    engine_send_input(engine, &wheel);
                    break;
                }
                case SDL_KEYDOWN:
                    if (!event.key.repeat) send_key(engine, ENGINE_INPUT_EVENT_KEY_DOWN, event.key.keysym.sym);
                    break;
                case SDL_KEYUP:
                    send_key(engine, ENGINE_INPUT_EVENT_KEY_UP, event.key.keysym.sym);
                    break;
                default:
                    break;
            }
        }

        if (pad) send_pad(pad, pad_id);

        const uint64_t now = SDL_GetTicks64();
        const uint32_t delta_ms = static_cast<uint32_t>(std::clamp<uint64_t>(now - last_ticks, 1, 100));
        last_ticks = now;

        const engine_result_t tick = engine_tick(engine, delta_ms);
        if (tick != ENGINE_RESULT_OK) {
            const char* why = engine_get_last_error(engine);
            const std::string reason = why ? why : "";
            log_line("engine_tick: %d %s", tick, reason.c_str());
            running = false; // the game has ended itself, or cannot go on
            if (reason.find("terminat") == std::string::npos) {
                tell("The game had to stop.", reason + "\n\nDetails are in sdmc:/Maitetsu/switch.log");
            }
            break;
        }
#if defined(KRKR_SWITCH_SHELL_TEST)
        SDL_GL_SwapWindow(window); // the stub only draws
        continue;
#endif
        // The engine shows a new picture itself, which waits for the screen. Without one nothing waits, so it is done here.
        uint32_t shown = 0;
        engine_get_frame_rendered_flag(engine, &shown);
        if (!shown) {
            const uint64_t spent = SDL_GetTicks64() - now;
            if (spent < 15) SDL_Delay(static_cast<Uint32>(15 - spent));
        }
    }

    engine_release_gamepads();
    engine_destroy(engine);
    if (pad) SDL_GameControllerClose(pad);
    SDL_GL_DeleteContext(gl);
    SDL_DestroyWindow(window);
    SDL_Quit();
    log_line("Maitetsu Switch shell exit");
    if (g_log) std::fclose(g_log);
    romfsExit();
    return 0;
}
