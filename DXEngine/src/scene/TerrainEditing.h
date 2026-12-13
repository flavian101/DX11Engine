#pragma once
#include "Scene.h"
#include "TerrainSculpt.h"
#include <memory>

namespace DXEngine
{
    namespace RHI { class IGraphicsDevice; }

    // ==================================================================
    // Editing a terrain's ground: what the sculpt tools do to a scene's terrain entity. No window, no mouse: the editor feeds it points
    // on the ground and the time, so a test drives it the same way.
    //
    //   1. A stroke begins (TerrainEditing::Stroke): the terrain becomes SCULPTED DATA if it was noise or a heightmap (those numbers cannot
    //      say "and then someone raised this hill"), gets a heightfield of its own (a duplicate shares the ground of its original until
    //      now), and, when another terrain in the scene uses the same data, its own data id.
    //   2. Every Move changes the heights under the brush and builds again only the chunks that have a changed sample or sit next to one.
    //   3. Finish keeps the result as a new REVISION of the data (TerrainDataStore) and names it in the settings: the scene now says
    //      "this ground, revision 7", which is what makes Undo, Redo and a play session able to bring any earlier stroke back.
    // ==================================================================
    namespace TerrainEditing
    {
        // Brings 'terrain' to the state the first stroke would: sculpted data, its own heightfield, its own data id. False when the entity
        // is no terrain. The scene's text changes when this converts (the source), so call it only when a stroke is really starting.
        bool MakeSculptable(Scene& scene, Entity terrain);

        // Builds again the chunks of 'terrain' that have a sample in 'changed' grown by one (normals look at their neighbours) and brings
        // each one's height range up to date. 'device' may be null (meshes without GPU buffers).
        void RebuildChunks(TerrainComponent& terrain, const SampleRect& changed, const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // Settings for a flat terrain: 'columns' x 'rows' samples (brought inside TerrainSettings' limits), 'spacing' metres apart, the
        // ground at height 0. (Noise with no amplitude: the first stroke turns it into sculpted data, like any other terrain.)
        TerrainSettings FlatSettings(uint32_t columns, uint32_t rows, float spacing);

        class Stroke
        {
        public:
            // 'terrain' must have a TerrainComponent; `startX`, `startZ` are the first point, in the terrain's own space (the ground
            // height there is what Flatten flattens to). valid() is false when it has nothing to edit.
            Stroke(Scene& scene, Entity terrain, TerrainTool tool, const TerrainBrush& brush, float startX, float startZ,
                   const std::shared_ptr<RHI::IGraphicsDevice>& device);

            bool valid() const { return m_Terrain != nullptr; }

            // The brush is at (x, z) (the terrain's own space) and 'dt' seconds passed. True when the ground changed.
            bool Move(float x, float z, float dt);

            // Ends the stroke. When it changed the ground, the result becomes a new revision named in the terrain's settings: true.
            // False (and nothing published) when the stroke changed nothing.
            bool Finish();

            bool changed() const { return m_Changed; }

        private:
            TerrainComponent* m_Terrain = nullptr;
            std::shared_ptr<RHI::IGraphicsDevice> m_Device;
            std::unique_ptr<TerrainSculpt::Stroke> m_Stroke;
            bool m_Changed = false;
        };
    }
}
