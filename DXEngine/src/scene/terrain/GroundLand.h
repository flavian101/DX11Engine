#pragma once
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/terrain/Heightfield.h"
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace DXEngine
{
    namespace RHI { class IGraphicsDevice; }

    // ==================================================================
    // GroundLand: the terrains of a scene as one ground, and changing it in a way that can be taken back.
    //
    // Things that shape the ground by themselves (a river's bed, GroundShaping) write down in a GroundRecord what they changed, as a
    // difference. So the ground can always be looked at without them, they can be taken away and laid down again somewhere else, and what
    // somebody sculpted meanwhile stays.
    // ==================================================================
    namespace GroundLand
    {
        constexpr float kNone = std::numeric_limits<float>::infinity();       // no ground here

        // A terrain that is moved, but not turned or scaled (only those can be shaped by things that lie in the world).
        struct Land
        {
            Entity entity;
            const Heightfield* ground = nullptr;
            float x = 0.0f, y = 0.0f, z = 0.0f;       // world position of its middle
            uint64_t id = 0;                          // its data id
            std::unordered_map<uint32_t, float> dug;  // what was changed, to see the land without it

            float Left() const { return x - ground->Width() * 0.5f; }
            float Front() const { return z - ground->Depth() * 0.5f; }
            bool Holds(float wx, float wz) const
            {
                return std::fabs(wx - x) <= ground->Width() * 0.5f + 1e-3f && std::fabs(wz - z) <= ground->Depth() * 0.5f + 1e-3f;
            }
            bool Hole(float wx, float wz) const { return ground->HoleAt(wx - x, wz - z); }
            // the height of a sample as it was before
            float Sample(uint32_t c, uint32_t r) const
            {
                float h = ground->At(c, r);
                if (!dug.empty())
                    if (const auto it = dug.find(r * ground->Columns() + c); it != dug.end()) h -= it->second;
                return h;
            }
            float Height(float wx, float wz) const;
            // Without what the record says was changed in it, too.
            void Without(const GroundRecord& record);
        };

        // Every such terrain. World matrices must be current.
        std::vector<Land> All(Scene& scene);

        // Where terrains lie over each other the ground is what one sees from above (as TerrainQuery::HeightAt): the highest that is not cut
        // away there. 'top' starts as kNone, 'topIsHole' as true.
        void OnTop(float& top, bool& topIsHole, float height, bool hole);
        float HeightOf(const std::vector<Land>& land, float x, float z);              // kNone where there is none

        // Gives samples (row * columns + column) of a terrain new heights: one new revision of its data. 'dataId': the id its data has now
        // (it gets data of its own when it was noise, or shared it). True when any height changed.
        bool SetHeights(Scene& scene, Entity terrain, const std::unordered_map<uint32_t, float>& heights, const std::shared_ptr<RHI::IGraphicsDevice>& device, uint64_t& dataId);

        // ---- terrains that could not be loaded
        bool IsLoaded(Scene& scene, uint64_t dataId);
        // The terrains that could not be loaded and have the ground with this id (a deleted one's is nobody's; a duplicate has the same).
        std::vector<Entity> WaitingFor(Scene& scene, uint64_t dataId);
        // What 'was' says was changed in terrains that are not in 'land' and only could not be loaded: it stays written down, and is put back
        // once that terrain is there again.
        void KeepWaiting(Scene& scene, const std::vector<Land>& land, const GroundRecord* was, GroundRecord& now);
        // True when a terrain the record waited for is there again.
        bool Waits(const GroundRecord* record);
        bool WaitIsOver(Scene& scene, const GroundRecord* record);
        // Whoever has this record goes: what could not be put back is the terrain's to remember. FillIn puts it back once the terrain is there.
        void LeaveWithTerrains(Scene& scene, const GroundRecord& record);
        bool FillInAll(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device);
    }
}
