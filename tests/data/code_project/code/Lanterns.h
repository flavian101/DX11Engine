#pragma once
#include "game/GameCode.h"
#include "scene/Uuid.h"
#include <memory>

// A light that burns while somebody is in its Trigger.
struct LanternComponent
{
    float glow = 40.0f;                  // the light's intensity while it burns
    DXEngine::Uuid trigger;              // null: always
};

// Goes left and right with the player's keys.
struct CartComponent
{
    float speed = 3.0f;                  // m/s
};

std::unique_ptr<DXEngine::IGameSystem> MakeLanternSystem();
std::unique_ptr<DXEngine::IGameSystem> MakeCartSystem(DXEngine::PlayerInputSource input);
