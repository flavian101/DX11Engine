#pragma once
#include "scene/terrain/TerrainStitch.h"
#include "scene/water/TerrainWater.h"
#include <memory>

namespace DXEngine
{
    class Scene;
    struct FoliageModels;
    namespace RHI { class IGraphicsDevice; }

    // The foliage of every terrain that has a FoliageComponent, placed on its ground: the instance matrices per tile and type (FoliageCache),
    // worked out again only for the tiles that changed. The renderer reads them; it never builds them. 'shapes' are the built-in models every
    // foliage draws its types without a model of their own with: made from 'device' the first time they are needed, and kept by the caller.
    namespace FoliageSystem
    {
        void Update(Scene& scene, std::shared_ptr<const FoliageModels>& shapes, const std::shared_ptr<RHI::IGraphicsDevice>& device);
        void Update(Scene& scene);          // without a GPU (tests, tools): the shapes have their triangles only
        // Before 'alive' is replaced by a copy of itself read from text (undo, leaving the game: SceneSnapshot), the plants' matrices
        // are kept: the next Update gives each terrain of the new scene (the same entity, its ground the same size) the matrices
        // already worked out, and works out again only the tiles whose plants or ground differ. What is not taken is let go then.
        void KeepBuilt(Scene& alive);
        size_t KeptCount(const Scene& scene);       // (tests)
    }

    // Everything the world systems keep across a scene put back from text (SceneSnapshot calls it just before loading).
    void KeepBuiltWorld(Scene& alive);

    // ==================================================================
    // WorldSystems: what the world derives from its terrains once a frame, after TransformSystem and before the scene is drawn. The editor and
    // the game run the same one, so a game sees the same seams, water and plants as the editor did.
    //
    //   TerrainSeams    the lighting across the joins between neighbouring terrains
    //   FoliageSystem   the rocks and plants placed on the ground
    //   WaterBodies     the meshes of seas, lakes and rivers, built from the ground
    //   RockSystem      the meshes of rocks, built from their settings and sculpting
    //   ScatterSystem   what the Scatters place on all of those, by their rules (on worker threads: it follows a moment later)
    //
    // Settle() is the part that changes the scene's DATA rather than what is derived from it: rivers dig their beds for the course they have
    // now. The editor calls it just before it records an undo step, so a river edit and its digging are one step.
    // ==================================================================
    class WorldSystems
    {
    public:
        // A brush is reshaping the ground right now: water and seam chunks wait for it to end instead of being rebuilt every frame.
        void SetShapingGround(bool shaping) { m_Shaping = shaping; }
        bool ShapingGround() const { return m_Shaping; }

        // True when a mesh was rebuilt.
        bool Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // Rivers whose course changed dig again. True when a terrain changed (a new revision of its data).
        static bool Settle(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device);

    private:
        TerrainSeams m_Seams;
        WaterBodies  m_Water;
        std::shared_ptr<const FoliageModels> m_FoliageShapes;
        bool m_Shaping = false;
    };
}
