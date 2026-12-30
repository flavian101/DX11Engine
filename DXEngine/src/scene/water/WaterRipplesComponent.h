#pragma once
#include "scene/water/RippleField.h"
#include <cstdint>
#include <memory>

namespace DXEngine
{
    struct RippleDraw;                                       // the rings as the shader reads them (renderer/Systems/RippleGpu.h)

    // The rings on one body of water while the game runs (written by WaterRipplesSystem; never saved, a copy starts anew).
    struct WaterRipplesRuntime
    {
        std::shared_ptr<RippleField> field;                  // null: the game does not run, or no water of it is near the player
        float between = 1.0f;                                // where the picture is, from the step before the last (0) to the last (1)
        uint64_t version = 0;                                // changes with what there is to see
        std::shared_ptr<RippleDraw> draw;                    // the renderer's (RippleGpu::Update), kept as long as the component

        WaterRipplesRuntime() = default;
        WaterRipplesRuntime(const WaterRipplesRuntime&) {}
        WaterRipplesRuntime& operator=(const WaterRipplesRuntime&) { Clear(); return *this; }
        void Clear() { field.reset(); between = 1.0f; Changed(); }
        void Changed() { ++version; }
    };

    enum class RippleDetail : uint8_t { Fine = 0, Normal, Coarse };      // cells of 8, 12.5 and 25 cm: 20, 32 and 64 m of water round the player

    // ------------------------------------------------------------------
    // Water ripples: on a body of water (WaterComponent). While the game runs, characters and Rigid bodies that move in it make rings and
    // leave a wake, and it can rain on it. Without it water is not touched by anything and costs what it did.
    //
    // Only the water round the player answers (RippleField's window). The surface stays flat: rings are seen by the light on them.
    // ------------------------------------------------------------------
    struct WaterRipplesComponent
    {
        float strength = 1.0f;                               // how high what moves in it pushes the water
        float fade = 4.0f;                                   // seconds until a ring is as good as gone
        float rain = 0.0f;                                   // drops a second on a square metre
        RippleDetail detail = RippleDetail::Normal;

        WaterRipplesRuntime runtime;
    };

    // ------------------------------------------------------------------
    // Water disturber: something that moves in water and is neither a character nor a Rigid body (a boat on a Mover, a mill wheel), or one that
    // is and should make more or less of it than by itself. A ball round the entity's place.
    // ------------------------------------------------------------------
    struct WaterDisturberComponent
    {
        float radius = 0.5f;                                 // metres
        float strength = 1.0f;                               // 0: none at all
    };
}
