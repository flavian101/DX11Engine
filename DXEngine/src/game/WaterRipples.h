#pragma once
// ============================================================================
// WaterRipples: what moves in water makes rings in it while the game runs (WaterRipplesComponent). A GameRuntime system like the others,
// after everything that moves has moved:
//
//   who      characters (their capsule), Rigid bodies (their shape), and whatever has a Water disturber
//   where    a window of water round the player: the character that holds the camera, else what the camera looks at
//   how      each pushes a dome into the water where it is and takes it back where it was (RippleField::Push), in the field's own small steps,
//            so what stands still does nothing and a quick thing leaves a closed wake at any frame rate
//
// It writes WaterRipplesComponent::runtime only. A scene without that component costs a look into the registry.
// ============================================================================
#include "scene/GameRuntime.h"
#include <memory>

namespace DXEngine
{
    namespace GameSystems
    {
        std::unique_ptr<IGameSystem> MakeWaterRipplesSystem();
    }
}
