/**
 * @file EngineLoop.cpp
 * @brief EngineLoop implementation — engine main loop + input event forwarding.
 *
 * This is the Phase 3 core: it drives Application::Run() per frame and
 * converts EngineInputEvent into TVP input events posted to the
 * engine's event queue.
 */

#include "EngineLoop.h"
#include "CloseRequest.h"
#include "TouchGestures.h"
#include "FilmTaps.h"
#include "Gamepads.h"
#include "FilmLayers.h"
#include "SavedPicture.h"
#include "UpperBar.h"
#include <algorithm>
#include <chrono>

#include <spdlog/spdlog.h>

#include "Application.h"
#include "ConfigManager/IndividualConfigManager.h"
#include "ConfigManager/GlobalConfigManager.h"
#include "Platform.h"
#include "SysInitIntf.h"
#include "RenderManager.h"
#include "TickCount.h"
#ifdef __APPLE__
#include <malloc/malloc.h>
#endif

// TVP input event classes + TVPPostInputEvent
#include "WindowIntf.h"
#include "WindowImpl.h"
#include "tvpinputdefs.h"
#include "LayerIntf.h"
#include "LayerManager.h"
#include "D3DTrace.h" // EffectLog.h
#include "EventIntf.h"

// Forward declarations for functions used by the engine core
extern bool TVPCheckStartupPath(const std::string& path);
extern void TVPForceSwapBuffer();

// ---------------------------------------------------------------------------
// Global state — previously in MainScene.cpp, now owned by EngineLoop
// ---------------------------------------------------------------------------

static void (*s_postUpdate)() = nullptr;
void TVPSetPostUpdateEvent(void (*f)()) { s_postUpdate = f; }

// Async key/mouse state table — indexed by Windows VK code
// Bit 0 = currently pressed, Bit 4 = was pressed since last query
static tjs_uint8 s_scancode[0x200] = {};

bool TVPGetKeyMouseAsyncState(tjs_uint keycode, bool getcurrent) {
    if (keycode >= sizeof(s_scancode) / sizeof(s_scancode[0]))
        return false;
    tjs_uint8 code = s_scancode[keycode];
    s_scancode[keycode] &= 1;
    return code & (getcurrent ? 1 : 0x10);
}

bool TVPGetJoyPadAsyncState(tjs_uint keycode, bool getcurrent) {
    if (keycode >= sizeof(s_scancode) / sizeof(s_scancode[0]))
        return false;
    tjs_uint8 code = s_scancode[keycode];
    s_scancode[keycode] &= 1;
    return code & (getcurrent ? 1 : 0x10);
}

int TVPDrawSceneOnce(int interval) {
    static tjs_uint64 lastTick = TVPGetRoughTickCount32();
    tjs_uint64 curTick = TVPGetRoughTickCount32();
    int remain = interval - static_cast<int>(curTick - lastTick);
    if (remain <= 0) {
        if (s_postUpdate)
            s_postUpdate();
        TVPForceSwapBuffer();
        lastTick = curTick;
        return 0;
    } else {
        return remain;
    }
}

// ---------------------------------------------------------------------------
// EngineLoop singleton
// ---------------------------------------------------------------------------

static EngineLoop* s_instance = nullptr;
extern bool TVPTerminated; // SysInitImpl.h
static TouchGestures s_gestures;

// The game as UpperBar.h needs it
struct BarWorld {
    using Part = std::pair<size_t, const tTJSNI_BaseLayer*>; // of which primary layer; only compared later, never used
    using Parts = std::vector<Part>;

    static tTVPDrawDevice* Device() {
        return TVPMainWindow ? dynamic_cast<tTVPDrawDevice*>(TVPMainWindow->GetDrawDevice()) : nullptr;
    }
    static tTVPRect Picture() {
        const auto* device = Device();
        return device ? device->GetPictureRect() : tTVPRect(0, 0, 0, 0);
    }
    template <typename Each>
    static void Managers(Each&& each) {
        auto* device = Device();
        for (size_t i = 0; device; ++i) {
            auto* any = device->GetLayerManagerAt(i);
            if (!any) break;
            tjs_int w = 0, h = 0;
            if (auto* manager = dynamic_cast<tTVPLayerManager*>(any); manager && manager->GetPrimaryLayerSize(w, h) && w > 0 && h > 0) each(i, manager, w, h);
        }
    }
    // The layer at a place given as parts of the picture, or the narrow one that holds it
    static const tTJSNI_BaseLayer* At(tTVPLayerManager* manager, double x, double y) {
        auto* root = manager->GetPrimaryLayer();
        if (!root) return nullptr;
        const double w = root->GetWidth(), h = root->GetHeight();
        auto* layer = manager->GetMostFrontChildAt(static_cast<tjs_int>(x * w), static_cast<tjs_int>(y * h), nullptr, true);
        const auto narrow = [&](const tTJSNI_BaseLayer* l) { return l && l != root && l->GetHeight() < h * 0.4; };
        if (!narrow(layer)) return nullptr;
        while (narrow(layer->GetParent())) layer = layer->GetParent();
        return layer;
    }
    Parts edge() {
        Parts parts;
        Managers([&](size_t i, tTVPLayerManager* manager, tjs_int, tjs_int) {
            for (const double y : { 0.002, 0.015, 0.035 })
                for (int x = 1; x < 24; ++x)
                    if (const Part part{ i, At(manager, x / 24.0, y) }; part.second && std::find(parts.begin(), parts.end(), part) == parts.end()) parts.push_back(part);
        });
        return parts;
    }
    bool in(const Part& part, double x, double y) {
        const tTVPRect p = Picture();
        bool found = false;
        if (p.get_width() > 0 && p.get_height() > 0)
            Managers([&](size_t i, tTVPLayerManager* manager, tjs_int, tjs_int) {
                if (i == part.first) found = At(manager, (x - p.left) / p.get_width(), (y - p.top) / p.get_height()) == part.second;
            });
        return found;
    }
    bool modal() {
        bool any = false;
        Managers([&](size_t, tTVPLayerManager* manager, tjs_int, tjs_int) { any = any || manager->GetCurrentModalLayer(); });
        return any;
    }
    double depth(double y) {
        const tTVPRect p = Picture();
        return p.get_height() > 0 ? (y - p.top) / p.get_height() : 1.0;
    }
    static void Mouse(double x, double y) {
        const tTVPRect p = Picture();
        auto* win = TVPMainWindow;
        if (!win || p.get_width() <= 0 || p.get_height() <= 0) return;
        const auto sx = static_cast<tjs_int>(p.left + x * p.get_width()), sy = static_cast<tjs_int>(p.top + y * p.get_height());
        if (win->GetForm()) win->GetForm()->UpdateCursorPos(sx, sy);
        TVPPostInputEvent(new tTVPOnMouseMoveInputEvent(win, sx, sy, 0));
    }
    // From below to the very edge, for only a mouse that moves is noticed.
    void toEdge() {
        if (D3DTrace::on()) D3DTrace::say("bar: the mouse goes to the edge, there now " + std::to_string(edge().size())); // EffectLog.h
        for (const double y : { 0.15, 0.05, 0.001 }) Mouse(0.5, y);
    }
    void toRest() {
        if (D3DTrace::on()) D3DTrace::say("bar: the mouse goes away, there now " + std::to_string(edge().size())); // EffectLog.h
        static constexpr double places[][2] = { { 0.5, 0.45 }, { 0.5, 0.33 }, { 0.03, 0.45 }, { 0.97, 0.45 }, { 0.25, 0.45 }, { 0.75, 0.45 } };
        for (const auto& place : places) {
            bool free = true;
            Managers([&](size_t, tTVPLayerManager* manager, tjs_int, tjs_int) { free = free && !At(manager, place[0], place[1]); });
            if (free) return Mouse(place[0], place[1]);
        }
        Mouse(0.5, 0.45);
    }
};
static BarWorld s_bar_world;
static UpperBar<BarWorld> s_bar(s_bar_world);
static FilmTaps s_film_taps;

static int64_t Now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

EngineLoop::EngineLoop() = default;

EngineLoop::~EngineLoop() {
    if (s_instance == this) {
        s_instance = nullptr;
    }
}

EngineLoop* EngineLoop::GetInstance() {
    return s_instance;
}

EngineLoop* EngineLoop::CreateInstance() {
    if (!s_instance) {
        s_instance = new EngineLoop();
    }
    return s_instance;
}

void EngineLoop::Start() {
    update_enabled_ = true;
}

void EngineLoop::BeginFrame() {
    static bool told = false; // EffectLog.h
    if (!told && D3DTrace::on()) told = true, D3DTrace::say("bar: frames are counted"); // EffectLog.h
    s_gestures.tick(Now(), [this](const EngineInputEvent& e) { Finger(e); });
    s_bar.tick(Now());
    SavedPicture::look(Now());
    FollowGamepads(Now());
}

void EngineLoop::FollowGamepads(int64_t now) {
    auto& pads = Gamepads::shared();
    if (pads.confirmedTwice(now, TVPFilmIsOn())) {
        pads.release();
        TVPEndFilms();
    }
    pads.tick(now, [this](int key, bool down, bool again) {
        EngineInputEvent e;
        e.type = down ? kEngineInputKeyDown : kEngineInputKeyUp;
        e.key_code = key;
        e.modifiers = again ? TVP_SS_REPEAT : 0;
        Dispatch(e);
    });
}

void EngineLoop::EndFrame() {
    if (!CloseRequest::granted.exchange(false) || TVPTerminated) return;
    // The user has said yes. The game hears of it first, as when its window is closed on a PC, for it may have something to save;
    // what it answers does not matter any more.
    CloseRequest::confirm = false;
    if (D3DTrace::on()) D3DTrace::say("close: the user agreed, the game is told"); // EffectLog.h
    try {
        if (TVPMainWindow) TVPMainWindow->OnClose();
    } catch (...) {
        spdlog::warn("the game failed while it was told that it closes");
    }
    if (D3DTrace::on()) D3DTrace::say(TVPTerminated ? "close: it ended itself" : "close: ended by the app"); // EffectLog.h
    if (!TVPTerminated) TVPTerminateAsync(0);
}

void EngineLoop::Tick(float delta) {
    if (!started_)
        return;
    BeginFrame();
    ::Application->Run();
    EndFrame();
    iTVPTexture2D::RecycleProcess();
    if (s_postUpdate)
        s_postUpdate();
}

bool EngineLoop::StartupFrom(const std::string& path) {
    if (!TVPCheckStartupPath(path)) {
        return false;
    }

    IndividualConfigManager* pCfgMgr = IndividualConfigManager::GetInstance();
    auto sepPos = path.find_last_of("/\\");
    if (sepPos != std::string::npos) {
        pCfgMgr->UsePreferenceAt(path.substr(0, sepPos));
    }

    DoStartup(path);
    return true;
}

void EngineLoop::DoStartup(const std::string& path) {
    spdlog::info("EngineLoop::DoStartup starting game from: {}", path);

    ::Application->StartApplication(path);

#ifdef __APPLE__
    malloc_zone_pressure_relief(nullptr, 0);
#endif

    // Run one frame immediately (matches original behavior)
    Tick(0);

    started_ = true;
    update_enabled_ = true;

    spdlog::info("EngineLoop::DoStartup complete");
}

// ---------------------------------------------------------------------------
// Input event handling
// ---------------------------------------------------------------------------

uint32_t EngineLoop::ConvertModifiers(int32_t modifiers) {
    // engine_api modifiers use the same bit layout as TVP_SS_* flags:
    //   bit 0 = Shift  (TVP_SS_SHIFT = 0x01)
    //   bit 1 = Alt    (TVP_SS_ALT   = 0x02)
    //   bit 2 = Ctrl   (TVP_SS_CTRL  = 0x04)
    //   bit 3 = Left   (TVP_SS_LEFT  = 0x08)
    //   bit 4 = Right  (TVP_SS_RIGHT = 0x10)
    //   bit 5 = Middle (TVP_SS_MIDDLE= 0x20)
    return static_cast<uint32_t>(modifiers) & 0xFF;
}

bool EngineLoop::HandleInputEvent(const EngineInputEvent& event) {
    bool known = true;
    s_gestures.handle(event, Now(), [&](const EngineInputEvent& e) { known = Finger(e); }, [] { s_bar.together(Now()); });
    return known;
}

EngineInputEvent EngineLoop::BelowUpperEdge(EngineInputEvent event) {
    if (event.type != kEngineInputPointerDown && event.type != kEngineInputPointerMove && event.type != kEngineInputPointerUp)
        return event;
    auto* win = TVPMainWindow;
    auto* device = win ? dynamic_cast<tTVPDrawDevice*>(win->GetDrawDevice()) : nullptr;
    if (!device) return event;
    const tTVPRect picture = device->GetPictureRect();
    event.y = std::max(event.y, picture.top + picture.get_height() * 0.04);
    return event;
}

bool EngineLoop::Finger(const EngineInputEvent& event) {
    if (s_film_taps.takes(event, Now(), TVPFilmIsOn(), [] { TVPEndFilms(); })) return true;
    if (s_bar.takes(event, Now())) return true;
    return Dispatch(s_bar.open() ? event : BelowUpperEdge(event));
}

bool EngineLoop::Dispatch(const EngineInputEvent& event) {
    switch (event.type) {
        case kEngineInputPointerDown:
            Gamepads::shared().touched();
            HandlePointerDown(event);
            return true;
        case kEngineInputPointerMove:
            HandlePointerMove(event);
            return true;
        case kEngineInputPointerUp:
            HandlePointerUp(event);
            return true;
        case kEngineInputPointerScroll:
            HandlePointerScroll(event);
            return true;
        case kEngineInputKeyDown:
            HandleKeyDown(event);
            return true;
        case kEngineInputKeyUp:
            HandleKeyUp(event);
            return true;
        case kEngineInputTextInput:
            HandleTextInput(event);
            return true;
        case kEngineInputBack:
            // "Back" is a click of the right mouse button, which every screen
            // of a KAG game takes as cancel. Not all of them know Escape.
            {
                EngineInputEvent click = event;
                click.button = 1;
                HandlePointerDown(click);
                HandlePointerUp(click);
            }
            return true;
        default:
            spdlog::warn("EngineLoop::HandleInputEvent: unknown event type {}",
                         event.type);
            return false;
    }
}

void EngineLoop::HandlePointerDown(const EngineInputEvent& event) {
    auto* win = TVPMainWindow;
    if (!win) return;

    const tjs_int x = static_cast<tjs_int>(event.x);
    const tjs_int y = static_cast<tjs_int>(event.y);
    const uint32_t shift = ConvertModifiers(event.modifiers);

    // Update cached cursor position for Layer.cursorX/cursorY queries
    if (win->GetForm())
        win->GetForm()->UpdateCursorPos(x, y);

    // A mouse always arrives at a place before it is pressed there, and some
    // menus open on that. A finger does not, so say it.
    TVPPostInputEvent(new tTVPOnMouseMoveInputEvent(win, x, y, shift));

    // Map button index: 0=left, 1=right, 2=middle (matches tTVPMouseButton)
    tTVPMouseButton mb = mbLeft;
    if (event.button == 1)
        mb = mbRight;
    else if (event.button == 2)
        mb = mbMiddle;

    // Update scancode for mouse button async state
    uint16_t vk = 0;
    switch (mb) {
        case mbLeft:   vk = 0x01; break; // VK_LBUTTON
        case mbRight:  vk = 0x02; break; // VK_RBUTTON
        case mbMiddle: vk = 0x04; break; // VK_MBUTTON
        default: break;
    }
    if (vk < sizeof(s_scancode) / sizeof(s_scancode[0])) {
        s_scancode[vk] = 0x11; // pressed + was-pressed
    }

    // Combine mouse button state into shift flags
    uint32_t flags = shift;
    switch (mb) {
        case mbLeft:   flags |= TVP_SS_LEFT;   break;
        case mbRight:  flags |= TVP_SS_RIGHT;  break;
        case mbMiddle: flags |= TVP_SS_MIDDLE; break;
        default: break;
    }

    last_mouse_down_x_ = x;
    last_mouse_down_y_ = y;

    TVPPostInputEvent(
        new tTVPOnMouseDownInputEvent(win, x, y, mb, flags));
}

void EngineLoop::HandlePointerMove(const EngineInputEvent& event) {
    auto* win = TVPMainWindow;
    if (!win) return;

    const tjs_int x = static_cast<tjs_int>(event.x);
    const tjs_int y = static_cast<tjs_int>(event.y);
    const uint32_t shift = ConvertModifiers(event.modifiers);

    // Update cached cursor position for Layer.cursorX/cursorY queries
    if (win->GetForm())
        win->GetForm()->UpdateCursorPos(x, y);

    TVPPostInputEvent(
        new tTVPOnMouseMoveInputEvent(win, x, y, shift));
}

void EngineLoop::HandlePointerUp(const EngineInputEvent& event) {
    auto* win = TVPMainWindow;
    if (!win) return;

    const tjs_int x = static_cast<tjs_int>(event.x);
    const tjs_int y = static_cast<tjs_int>(event.y);
    const uint32_t shift = ConvertModifiers(event.modifiers);

    // Update cached cursor position for Layer.cursorX/cursorY queries
    if (win->GetForm())
        win->GetForm()->UpdateCursorPos(x, y);

    tTVPMouseButton mb = mbLeft;
    if (event.button == 1)
        mb = mbRight;
    else if (event.button == 2)
        mb = mbMiddle;

    // Update scancode: clear pressed bit
    uint16_t vk = 0;
    switch (mb) {
        case mbLeft:   vk = 0x01; break;
        case mbRight:  vk = 0x02; break;
        case mbMiddle: vk = 0x04; break;
        default: break;
    }
    if (vk < sizeof(s_scancode) / sizeof(s_scancode[0])) {
        s_scancode[vk] &= ~1; // clear current-pressed, keep was-pressed
    }

    TVPPostInputEvent(
        new tTVPOnMouseUpInputEvent(win, x, y, mb, shift));

    // Post click event after mouse-up, matching the original Windows engine
    // which fires OnMouseClick (→ Window.onClick → PrimaryClick) after
    // OnMouseUp.  Uses the stored down position per original behavior.
    if (mb == mbLeft) {
        TVPPostInputEvent(
            new tTVPOnClickInputEvent(win, last_mouse_down_x_,
                                      last_mouse_down_y_));
    }
}

void EngineLoop::HandlePointerScroll(const EngineInputEvent& event) {
    auto* win = TVPMainWindow;
    if (!win) return;

    const tjs_int x = static_cast<tjs_int>(event.x);
    const tjs_int y = static_cast<tjs_int>(event.y);
    const uint32_t shift = ConvertModifiers(event.modifiers);

    // delta_y > 0 = scroll up, delta_y < 0 = scroll down
    // TVP expects wheel delta in units (positive = up)
    const tjs_int delta = static_cast<tjs_int>(event.delta_y * 120.0);

    if (delta != 0) {
        TVPPostInputEvent(
            new tTVPOnMouseWheelInputEvent(win, shift, delta, x, y));
    }
}

void EngineLoop::HandleKeyDown(const EngineInputEvent& event) {
    auto* win = TVPMainWindow;
    if (!win) return;

    tjs_uint key = static_cast<tjs_uint>(event.key_code);

    const uint32_t shift = ConvertModifiers(event.modifiers);

    // Update scancode state
    if (key < sizeof(s_scancode) / sizeof(s_scancode[0])) {
        s_scancode[key] = 0x11; // pressed + was-pressed
    }

    TVPPostInputEvent(
        new tTVPOnKeyDownInputEvent(win, key, shift));
}

void EngineLoop::HandleKeyUp(const EngineInputEvent& event) {
    auto* win = TVPMainWindow;
    if (!win) return;

    const tjs_uint key = static_cast<tjs_uint>(event.key_code);
    const uint32_t shift = ConvertModifiers(event.modifiers);

    // Update scancode: clear pressed bit
    if (key < sizeof(s_scancode) / sizeof(s_scancode[0])) {
        s_scancode[key] &= ~1;
    }

    TVPPostInputEvent(
        new tTVPOnKeyUpInputEvent(win, key, shift));
}

void EngineLoop::HandleTextInput(const EngineInputEvent& event) {
    auto* win = TVPMainWindow;
    if (!win) return;

    if (event.unicode_codepoint > 0 && event.unicode_codepoint <= 0xFFFF) {
        const tjs_char ch = static_cast<tjs_char>(event.unicode_codepoint);
        TVPPostInputEvent(
            new tTVPOnKeyPressInputEvent(win, ch));
    }
}
