#pragma once
// ============================================================================
// SceneIndex: where the meshes of a scene are, sorted into a tree of boxes, so that who wants what is in view, what reaches into a shadow or what is under
// the cursor looks at that and not at every object there is.
//
//     const SceneIndex& index = SceneIndex::UpToDate(scene);        // the scene's own; brought up to date by whoever asks
//     index.Find(volume, 1.05f, found);                             // everything with a MeshRenderer that may touch it
//     index.List(found, entities);                                  // in the order the scene keeps them
//
// It only NARROWS the choice: what it finds may touch the volume, and what it leaves out does not. Whether an object is really in view, drawn, hidden, a
// shadow's or clickable is for the caller to test, exactly as without it. So nothing about a picture can depend on how the tree happens to look.
//
// Nobody tells it anything, and so nobody can forget to: the fields of the components are written by everybody. UpToDate walks over the matrices (was this one
// written since the last time? TransformTracking::written says which TransformSystem::Update did it) and over the MeshRenderers (is it the same mesh?), a few
// nanoseconds each; a mesh that was made anew in place is noticed by its bounds. An object that moved gets a new box, and the boxes above it are made to fit.
//
// World matrices are read as they are: TransformSystem::Update first, as before drawing. A matrix written by hand needs TransformComponent::SetWorld.
// Like the scene itself it belongs to one thread at a time.
// ============================================================================
#include "ConvexVolume.h"
#include <DirectXMath.h>
#include <cstdint>
#include <entt/entt.hpp>
#include <unordered_map>
#include <vector>

namespace DXEngine
{
    class Mesh;
    class Scene;
    struct Ray;

    // What a search found: the places of objects in the index's order, as one bit each. Good until the scene changes.
    class FoundInScene
    {
    public:
        bool Has(uint32_t place) const { return (place >> 6) < m_Bits.size() && (m_Bits[place >> 6] >> (place & 63) & 1) != 0; }
        void Add(uint32_t place) { m_Bits[place >> 6] |= uint64_t(1) << (place & 63); }
        void Add(const FoundInScene& other);                        // what the other one found as well
        void Clear(uint32_t places) { m_Bits.assign((places + 63) / 64, 0); }
        const std::vector<uint64_t>& Bits() const { return m_Bits; }

    private:
        std::vector<uint64_t> m_Bits;
    };

    class SceneIndex
    {
    public:
        static const SceneIndex& UpToDate(Scene& scene);

        // Everything whose bounds may touch the volume, taken 'margin' times as large. Always among it: the sky, and skinned meshes (they are where the bones
        // of the Animator above them are, not where their own entity is).
        void Find(const ConvexVolume& volume, float margin, FoundInScene& out) const;
        // Everything whose bounds the ray may meet.
        void Find(const Ray& ray, FoundInScene& out) const;
        // Everything.
        void All(FoundInScene& out) const;

        // The entities found, in the order a view of the MeshRenderers goes through them. 'places' (when asked for): the place of each.
        void List(const FoundInScene& found, std::vector<entt::entity>& entities, std::vector<uint32_t>* places = nullptr) const;

        // How many objects with a mesh are switched on: what a picture without any culling would show.
        uint32_t Shown() const { return m_Shown; }
        uint32_t Size() const { return static_cast<uint32_t>(m_Walk.size()); }

        // For tests and curiosity.
        struct Counts { uint64_t sorted = 0; uint64_t moved = 0; uint32_t nodes = 0; uint32_t loose = 0; };      // whole trees made, boxes made new; now
        Counts GetCounts() const { return { m_Sorted, m_Moved, static_cast<uint32_t>(m_Nodes.size()), static_cast<uint32_t>(m_Loose.size()) }; }

    private:
        static constexpr uint32_t kNone = UINT32_MAX;
        static constexpr uint32_t kLeaf = 4;               // objects in the last boxes
        static constexpr uint32_t kLoose = 32;             // so many need no tree

        struct Box
        {
            DirectX::XMFLOAT3 min{ FLT_MAX, FLT_MAX, FLT_MAX }, max{ -FLT_MAX, -FLT_MAX, -FLT_MAX };       // (like this: nothing)
            bool Nothing() const { return min.x > max.x; }
            void Take(const Box& b);
            float Size() const { return Nothing() ? 0.0f : (max.x - min.x) + (max.y - min.y) + (max.z - min.z); }
            bool operator==(const Box& b) const { return min.x == b.min.x && min.y == b.min.y && min.z == b.min.z && max.x == b.max.x && max.y == b.max.y && max.z == b.max.z; }
        };
        enum class Where : uint8_t { Nowhere, Tree, Loose, Everywhere };      // no mesh; m_Boxes[at]; m_Loose[at]; no box can be made of its numbers
        struct Entry
        {
            entt::entity entity = entt::null;
            uint32_t mesh = kNone;                         // m_Meshes
            uint32_t place = kNone;                        // m_Walk
            uint32_t at = kNone;
            Where where = Where::Nowhere;
            bool moved = true;                             // its matrix is another one than its box was made with
        };
        struct MeshState
        {
            const Mesh* mesh = nullptr;
            uint32_t users = 0;
            bool valid = false;
            uint64_t lookedAt = 0, changed = 0;            // in which walk
            DirectX::XMFLOAT3 center{ 0, 0, 0 };           // its bounds, in its own space
            float radius = 0.0f;
            Box box;
        };
        struct Node                                        // the first half is the next node, the second half is 'second'; the objects of both stand side by side
        {
            Box box;
            uint32_t second = 0;                           // 0: a last one
            uint32_t parent = kNone;
            uint32_t first = 0, count = 0;                 // m_Boxes
        };
        struct LooseBox { Box box; uint32_t entry; };

        void Update(Scene& scene);
        uint32_t EntryOf(entt::entity entity);
        void UseMesh(Entry& entry, const Mesh* mesh);
        void Look(MeshState& state, const Mesh& mesh);
        void Put(uint32_t entry, const Box* box);          // null: it has none
        void TakeOut(Entry& entry);
        void Fit();
        bool FitNode(uint32_t node);                       // round what is in it; false: it fitted
        void Sort();
        uint32_t SortHalf(std::vector<LooseBox>& all, uint32_t first, uint32_t count, uint32_t parent);
        template<class Test> void Walk(const Test& test, FoundInScene& out) const;
        void AddEverywhere(FoundInScene& out) const;

        std::vector<Entry>     m_Entries;
        std::vector<uint32_t>  m_FreeEntries;
        std::vector<uint32_t>  m_EntryOf;                  // by the entity's number
        std::vector<uint32_t>  m_Walk;                     // place -> entry
        std::vector<MeshState> m_Meshes;
        std::vector<uint32_t>  m_FreeMeshes;
        std::unordered_map<const Mesh*, uint32_t> m_MeshOf;

        std::vector<Node>      m_Nodes;
        std::vector<Box>       m_Boxes;                    // the objects in the tree, neighbours side by side
        std::vector<uint32_t>  m_BoxEntry, m_BoxNode;      // whose; in which last node
        std::vector<LooseBox>  m_Loose;                    // new ones, looked at one by one until there are enough of them to sort everything again
        std::vector<uint32_t>  m_Everywhere;               // entries
        std::vector<uint32_t>  m_Always;                   // places: skinned meshes and the sky
        std::vector<uint32_t>  m_Changed;                  // boxes in the tree that are other ones than its nodes were made for
        uint32_t m_Gone = 0;                               // boxes in the tree whose object is not there any more
        double   m_Size = 0.0, m_SortedSize = 0.0;         // of all the nodes together: how well they are sorted; and when they had just been
        uint64_t m_Written = 0;                            // the last TransformSystem::Update whose matrices are in the boxes
        uint64_t m_Pass = 0, m_Sorted = 0, m_Moved = 0;
        uint32_t m_Shown = 0;
    };
}
