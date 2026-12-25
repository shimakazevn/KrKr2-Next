// A game that wants to close asks the app first, when the app wants to be asked (engine_set_confirm_close). The game goes on meanwhile: a
// box that the engine waits for would hold its thread, and the app with it when it goes to the background.
#pragma once
#include <atomic>

struct CloseRequest {
    inline static std::atomic<bool> confirm{ false }, asked{ false }, granted{ false };
    // True when the game has to stay for now
    static bool hold() {
        if(!confirm) return false;
        asked = true;
        return true;
    }
};
