#pragma once
#include "scene/Components.h"
#include "scene/water/RiverShape.h"
#include "scene/Scene.h"
#include "resources/mesh/MeshResource.h"
#include <DirectXMath.h>
#include <chrono>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include "scene/rock/LooseStones.h"

namespace DXEngine
{
    namespace RHI { class IGraphicsDevice; }
    struct WaterBed;

    // ==================================================================
    // Water bodies: a sea, a lake or a river whose surface is BUILT from the ground, so there is none under hills or over empty
    // space. An entity with a WaterComponent (the look) and one of SeaComponent / LakeComponent / RiverComponent (the shape);
    // its mesh and materials are generated (never saved) by WaterBodies.
    //
    //   Sea    all the ground below the entity's height, and with a 'reach' the open water round it: an ocean.
    //   Lake   only the hollow the entity stands in: a pond, a lake. Raise the entity and it fills further.
    //   River  a natural channel along a course (RiverShape), with stones; its bed is dug into the terrains and can be put back.
    //
    // World matrices must be current. No window, no mouse.
    // ==================================================================
    struct WaterSurface
    {
        std::vector<DirectX::XMFLOAT3> positions, normals, tangents;    // relative to the water entity
        std::vector<DirectX::XMFLOAT2> uvs;                             // river: metres across and metres downstream (falls: see FallSheets)
        std::vector<DirectX::XMFLOAT4> colors;                          // river: speed / 4, foam, 0 middle .. 1 bank, 0.5 + speed across / 8 (RiverSurface)
        // the water, then (a river) the falls, and last the river's own surface under the falls, which is not drawn
        std::vector<uint32_t> indices;
        uint32_t waterIndices = 0;                                      // how many of them are water
        uint32_t fallIndices = 0;
        std::vector<LooseStone> stones;                                 // relative to the water entity too
        bool spills = false;                                            // a lake: cut off at its reach, it would run on further
    };

    enum class WaterKind : uint8_t { River = 0, Lake, Sea };

    struct WaterLook { const char* name; WaterComponent water; };

    namespace TerrainWater
    {
        // Ready-made looks to start from, for any kind of water.
        const std::vector<WaterLook>& Looks();
        WaterComponent LookNamed(const char* name);

        // (The ground under a place or a ray: TerrainQuery.)

        WaterSurface Build(Scene& scene, Entity water);
        // How deep a lake or a sea is, and where it lies: the ground its mesh is made from. Null for anything else.
        std::shared_ptr<const WaterBed> BedOf(Scene& scene, Entity water);

        // Before 'alive' is replaced by a copy of itself read from text (undo, leaving the game: SceneSnapshot), the meshes of its lakes
        // and seas are kept: the next WaterBodies::Update gives each one of the new scene (the same entity, at the same place, over
        // the same ground) its mesh back instead of making it again. Rivers are made again. What is not taken is let go then.
        void KeepBuilt(Scene& alive);
        size_t KeptCount(const Scene& scene);           // (tests)
        // The river as it would be on the land as it is without its own bed.
        RiverShape ShapeOf(Scene& scene, Entity river);

        // New bodies. 'reach' 0 = the sea lies only over the ground. A river's course is places of the world (x, z), and may be
        // empty: points are added afterwards.
        Entity CreateSea(Scene& scene, float level, float reach, const std::shared_ptr<RHI::IGraphicsDevice>& device);
        Entity CreateLake(Scene& scene, float x, float z, float level, const std::shared_ptr<RHI::IGraphicsDevice>& device);
        // The highest level, up to 'level', at which a lake at (x, z) stays in its hollow: no further than 'reach' metres from
        // there (0 = no limit). At or below the ground at (x, z) when there is no hollow to hold any water (a slope).
        float LakeLevel(Scene& scene, float x, float z, float level, float reach);
        Entity CreateRiver(Scene& scene, const std::vector<DirectX::XMFLOAT3>& course, const std::shared_ptr<RHI::IGraphicsDevice>& device);
        // Makes an existing entity water of a kind (the Inspector's "Add component"). False when it cannot be.
        bool AddBody(Scene& scene, Entity entity, WaterKind kind);

        // ---- the river's bed
        // What the digging depends on: the course and the shape and channel settings.
        uint64_t CourseOf(Scene& scene, Entity river);
        // Puts back what the river dug before and, when it digs, digs for the course it has now. Each changed terrain gets one new
        // revision. True when a terrain changed.
        bool Dig(Scene& scene, Entity river, const std::shared_ptr<RHI::IGraphicsDevice>& device);
        // Dig for every river whose course is not the one its bed was dug for.
        // 'onlyWaiting': only what waited for a terrain that was not loaded (a scene that was just opened).
        bool DigChanged(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool onlyWaiting = false);
        // Puts back what the river dug (before it is deleted).
        bool Heal(Scene& scene, Entity river, const std::shared_ptr<RHI::IGraphicsDevice>& device);
    }

    // Builds the mesh of every water body again when it, or the ground, changed, and keeps its materials as its WaterComponent
    // says. Call once a frame after the transforms.
    // Which of a water mesh's indices are its surface: of a river the water it shows and the water under its falls, without its curtains;
    // of anything else all.
    std::vector<IndexRange> SurfaceParts(const MeshResource& mesh);

    class WaterBodies
    {
    public:
        // True when a mesh was built. None is while a brush stroke is under way ('stroking').
        bool Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, bool stroking = false);

    private:
        std::unordered_map<uint32_t, uint64_t> m_Built;        // entity -> what its mesh was built from
        std::unordered_map<uint32_t, uint64_t> m_Looks;        // entity -> the look its materials have
        // A river's surface depends on how fast it runs. While that is being changed (a slider, a flood in a game) the mesh stays as it is, and
        // is made again when it has stood still for a moment.
        struct Current { uint64_t rest = 0; float built = 0.0f, wanted = 0.0f; std::chrono::steady_clock::time_point since; };
        std::unordered_map<uint32_t, Current> m_Currents;
    };
}
