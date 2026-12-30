#pragma once
#include "scene/terrain/TerrainStitch.h"
#include "scene/water/TerrainWater.h"
#include "scene/water/WaterWaves.h"
#include <memory>

namespace DXEngine
{
    class Scene;
    struct FoliageModels;
    namespace RHI { class IGraphicsDevice; }

    // Everything the world systems keep across a scene put back from text (SceneSnapshot calls it just before loading).
    void KeepBuiltWorld(Scene& alive);

    // ==================================================================
    // WorldSystems: what the world derives from its terrains once a frame, after TransformSystem and before the scene is drawn. The editor and
    // the game run the same one, so a game sees the same seams, water and plants as the editor did.
    //
    //   TerrainSeams    the lighting across the joins between neighbouring terrains
    //   WaterBodies     the meshes of seas, lakes and rivers, built from the ground
    //   WaterWaves      the waves with a height of lakes and seas that have a WaterWavesComponent
    //   CliffSystem     the rock of steep ground, for terrains that have a CliffsComponent (on worker threads)
    //   RockSystem      the meshes of rocks, built from their settings and sculpting
    //   ScatterSystem   what the Scatters place on all of those, by their rules (on worker threads: it follows a moment later)
    //
    // Settle() is the part that changes the scene's DATA rather than what is derived from it: paths shape and paint the ground for the course
    // they have now (GroundShaping, GroundPainting), rivers dig their beds. The editor calls it just before it records an undo step, so
    // an edit of a path and what it does to the ground are one step.
    // ==================================================================
    class WorldSystems
    {
    public:
        // A brush is reshaping the ground right now: water and seam chunks wait for it to end instead of being rebuilt every frame.
        void SetShapingGround(bool shaping) { m_Shaping = shaping; }
        bool ShapingGround() const { return m_Shaping; }

        // 'now': how late it is in the game (GameClock::Now), for the waves. True when a mesh was rebuilt.
        bool Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, double now = 0.0);

        // Paths and rivers whose course changed do it again. True when a terrain changed (a new revision of its data).
        // 'opened': the scene was just opened, only what waited for a missing terrain is done.
        static bool Settle(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool opened = false);

    private:
        TerrainSeams m_Seams;
        WaterBodies  m_Water;
        WaterWaves   m_Waves;
        std::shared_ptr<const FoliageModels> m_Shapes;      // the built-in rocks and plants, made the first time one is scattered
        bool m_Shaping = false;
    };
}
