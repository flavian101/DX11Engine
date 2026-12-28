#pragma once
#include "scene/Scene.h"
#include "scene/terrain/CliffMesher.h"
#include <memory>

namespace DXEngine
{
    namespace RHI { class IGraphicsDevice; }
    struct TerrainComponent;
    struct CliffJob;

    // What is worked out from a CliffsComponent, never saved. A copy shares the rock that is made, not work under way.
    struct CliffsRuntime
    {
        std::shared_ptr<const CliffSkin> skin;           // what is drawn, stood on and clicked; null: none made yet, or no steep ground
        std::shared_ptr<const CliffMesher> from;         // what it was made from (also when that gave no rock)
        std::shared_ptr<CliffJob> job;

        CliffsRuntime() = default;
        CliffsRuntime(const CliffsRuntime& o) : skin(o.skin), from(o.from) {}
        CliffsRuntime& operator=(const CliffsRuntime& o) { skin = o.skin; from = o.from; job.reset(); return *this; }
        CliffsRuntime(CliffsRuntime&&) = default;
        CliffsRuntime& operator=(CliffsRuntime&&) = default;
    };

    // ------------------------------------------------------------------
    // Cliffs: on a terrain, its steep ground is rock (CliffMesher): ledges, blocks and cracks that stand out of the ground, sink into it at
    // their edges, follow it when it is sculpted, are drawn with the terrain's own layers and are as solid as the terrain is. Without it a
    // terrain is as it was.
    // ------------------------------------------------------------------
    struct CliffsComponent
    {
        CliffSettings settings;
        CliffsRuntime runtime;
    };

    // CliffSystem (in WorldSystems): makes the rock on workers when the ground, its paint or the settings changed, only the pieces that
    // did; until it is done the last is shown.
    namespace CliffSystem
    {
        bool Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device);      // true when a terrain's rock is another one now
        // Until everything is as the settings say, waiting for the work: a game that starts, tests.
        void Finish(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device = nullptr);

        // The settings with the layers the terrain has for them: rockLayer, ledgeLayer >= 0.
        CliffSettings Resolved(const CliffSettings& settings, const TerrainComponent& terrain);

        // Before 'alive' is replaced by a copy of itself read from text (undo, leaving the game: SceneSnapshot).
        void KeepBuilt(Scene& alive);
    }
}
