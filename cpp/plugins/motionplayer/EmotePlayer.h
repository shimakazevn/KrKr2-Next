//
// Created by LiDon on 2025/9/15.
//
#pragma once

#include "ResourceManager.h"
#include "Player.h"

namespace motion {

    enum class MaskMode { MaskModeAlpha };

    class EmotePlayer : public Player {
    public:
        explicit EmotePlayer(ResourceManager rm) : Player(std::move(rm)) { _character = true; }
    };

} // namespace motion