#pragma once
// ============================================================================
// ShapeCache: the shapes made of meshes (hulls, triangles), kept. Making one of a heavy model takes a while, so it is made once: the
// second Play, a hundred copies of a rock and the editor's picture of it all use the same one. A shape is forgotten when its mesh is gone
// or was changed.
//
// All calls come from the thread that owns the scene (the main one); the slow part runs on workers.
// ============================================================================
#include "physics/ColliderShapes.h"
#include <DirectXMath.h>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace DXEngine
{
    class ShapeCache
    {
    public:
        static ShapeCache& Get();

        // The shape of each plan (null: none can be made of it). Waits for the ones that are not made yet, on every core, with the loading
        // bar when it takes long. 'made': how many were new.
        std::vector<PhysicsShapePtr> Make(const std::vector<ColliderShapes::Plan>& plans, size_t* made = nullptr);

        // A Hull or Triangles as lines to draw (PhysicsShapes::Lines, in the body's space; empty: it has no shape). Never waits: null while
        // a worker makes it.
        using Lines = std::shared_ptr<const std::vector<DirectX::XMFLOAT3>>;
        Lines LinesOf(const ColliderShapes::Plan& plan);

        // What a shape costs, once it is made. Never waits: null while a worker makes it.
        struct Known
        {
            PhysicsShapes::Cost cost;
            size_t drawn = 0;                    // the triangles of the model it was made from
            float makeMs = 0.0f;                 // on one core
            bool none = false;                   // no shape can be made of it
        };
        std::shared_ptr<const Known> CostOf(const ColliderShapes::Plan& plan);

        size_t Count() const;
        void Clear();

    private:
        struct Entry
        {
            std::vector<std::pair<std::weak_ptr<const MeshResource>, uint64_t>> meshes;     // and the version of each it was made from
            PhysicsShapePtr shape;
            bool shapeMade = false;
            std::shared_ptr<const Known> known;
            bool drawing = false;                // a worker is at its lines
            Lines lines;
        };
        static std::shared_ptr<const Known> MakeShape(const ColliderShapes::Plan& plan, const std::vector<DirectX::XMFLOAT3>& corners, PhysicsShapePtr& shape);
        std::shared_ptr<Entry> EntryOf(const ColliderShapes::Plan& plan);       // (m_Mutex held)

        mutable std::mutex m_Mutex;              // the entries' contents too
        std::unordered_map<std::string, std::shared_ptr<Entry>> m_Entries;
    };
}
