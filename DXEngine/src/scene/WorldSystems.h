#pragma once
#include "scene/terrain/TerrainStitch.h"
#include "scene/water/TerrainWater.h"
#include <memory>

namespace DXEngine
{
    class Scene;
    namespace RHI { class IGraphicsDevice; }

    // The foliage of every terrain placed on its ground: the instance matrices per tile (FoliageCache), worked out again only for the tiles
    // that changed. The renderer reads them; it never builds them.
    namespace FoliageSystem
    {
        void Update(Scene& scene);
    }

    // ==================================================================
    // WorldSystems: what the world derives from its terrains once a frame, after TransformSystem and before the scene is drawn. The editor and
    // the game run the same one, so a game sees the same seams, water and plants as the editor did.
    //
    //   TerrainSeams    the lighting across the joins between neighbouring terrains
    //   FoliageSystem   the rocks and plants placed on the ground
    //   WaterBodies     the meshes of seas, lakes and rivers, built from the ground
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
        bool m_Shaping = false;
    };
}
