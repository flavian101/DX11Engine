#pragma once
// ============================================================================
// ScatterPhysics: the solid things of a scene's Scatters (ScatterItem::solid) as bodies of a PhysicsWorld, but only where somebody is who could
// run into them: a forest has more trees than a world should hold. They come and go by the Scatter's tiles (32 m), nearest first and
// not too many in one frame, and go later than they come, so walking along a border does not make and drop them over and over.
//
// A body's 'user' is the entity of the Scatter. Used by ScenePhysics.
// ============================================================================
#include "physics/PhysicsWorld.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/Scene.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    struct ScatterResult;
    struct ScatterTile;

    class ScatterPhysics
    {
    public:
        static constexpr float  kComes = 40.0f, kGoes = 56.0f;       // metres from the nearest of 'around' to a tile
        static constexpr size_t kMostAtOnce = 1000;                  // things made solid in one frame, after the first (a tile is not split)

        // The number of the layer an item of a Scatter names (ScatterItem::layer).
        using LayerOf = std::function<int(const std::string& id, entt::entity scatter)>;
        // 'around': where the characters are. Once a frame, transforms current. True when bodies came or went.
        bool Update(Scene& scene, PhysicsWorld& world, const std::vector<DirectX::XMFLOAT3>& around, const LayerOf& layerOf = {});
        // Forgets everything; its world is gone.
        void Reset() { *this = ScatterPhysics(); }

        size_t Count() const { return m_Count; }                     // solid now

    private:
        struct Tile
        {
            entt::entity scatter, surface;
            uint32_t item = 0;                                       // ScatterItem::id
            std::shared_ptr<const ScatterTile> tile;
            DirectX::XMFLOAT4X4 rigid;                               // where its surface was
            std::vector<PhysicsWorld::Body> bodies;
            bool seen = false;
        };
        // What the bodies were made from: while none of it changes there is nothing to do.
        struct Source
        {
            entt::entity scatter, surface;
            std::shared_ptr<const ScatterResult> placed;             // (held, so that 'patch' stays this one's)
            const void* patch = nullptr;
            uint32_t item = 0;
            ScatterItem::Solid solid = ScatterItem::Solid::No;
            float width = 0.0f, height = 0.0f;
            int layer = PhysicsLayers::kWorld;
            std::vector<const void*> models;
            DirectX::XMFLOAT4X4 rigid;
            bool SameThings(const Source& o) const;                  // but for where they are
        };

        std::vector<Tile> m_Tiles;
        std::vector<Source> m_Sources;
        std::vector<DirectX::XMFLOAT3> m_Around;                     // as of the last time the distances were looked at
        size_t m_Count = 0;
        bool m_Waiting = false;                                      // tiles that did not fit into the last frame
        bool m_Started = false;
    };
}
