#include "dxpch.h"
#include "SurfaceProbe.h"
#include "core/BusyWork.h"
#include "core/JobSystem.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshBvh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/AnimationSystem.h"
#include "scene/Components.h"
#include "scene/EditorFlags.h"
#include "scene/Ray.h"
#include "scene/ScenePicking.h"
#include "scene/terrain/TerrainQuery.h"
#include <cfloat>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

using namespace DirectX;

namespace DXEngine
{
    namespace
    {
        constexpr size_t kInlineTriangles = 4000;            // a pose this small is prepared on the spot

        // A skinned mesh as it was imported, read once out of its buffers.
        struct BindMesh
        {
            std::vector<XMFLOAT3> positions;
            std::vector<XMINT4> bones;
            std::vector<XMFLOAT4> weights;
            std::vector<MeshBvh::Corners> triangles;
        };

        template <typename T>
        void ReadAttribute(const VertexData& vertices, RHI::VertexAttributeType type, std::vector<T>& out)
        {
            const RHI::VertexAttribute* attribute = vertices.GetLayout().FindAttribute(type);
            if (!attribute) return;
            const uint8_t* bytes = static_cast<const uint8_t*>(vertices.GetVertexData(attribute->Slot)) + attribute->Offset;
            const size_t stride = vertices.GetLayout().GetStride(attribute->Slot);
            out.resize(vertices.GetVertexCount());
            for (size_t i = 0; i < out.size(); ++i) std::memcpy(&out[i], bytes + i * stride, sizeof(T));
        }

        std::shared_ptr<const BindMesh> ReadBindMesh(const MeshResource& mesh)
        {
            auto bind = std::make_shared<BindMesh>();
            const VertexData& vertices = *mesh.GetVertexData();
            ReadAttribute(vertices, RHI::VertexAttributeType::Position, bind->positions);
            ReadAttribute(vertices, RHI::VertexAttributeType::BlendIndices, bind->bones);
            ReadAttribute(vertices, RHI::VertexAttributeType::BlendWeights, bind->weights);
            bind->triangles = MeshBvh::GatherCorners(mesh);
            return bind;
        }

        // The mesh in a pose, in the skeleton's space: the same sum as the vertex shader's (the bones are stored transposed, for it).
        std::shared_ptr<const MeshBvh> BuildPosed(const BindMesh& bind, const std::vector<XMFLOAT4X4>& pose)
        {
            std::vector<XMFLOAT4X4> rows(pose.size());
            for (size_t i = 0; i < pose.size(); ++i) XMStoreFloat4x4(&rows[i], XMMatrixTranspose(XMLoadFloat4x4(&pose[i])));
            std::vector<XMFLOAT3> at(bind.positions.size());
            for (size_t i = 0; i < at.size(); ++i)
            {
                const XMVECTOR p = XMLoadFloat3(&bind.positions[i]);
                const int bone[4] = { bind.bones[i].x, bind.bones[i].y, bind.bones[i].z, bind.bones[i].w };
                const float weight[4] = { bind.weights[i].x, bind.weights[i].y, bind.weights[i].z, bind.weights[i].w };
                XMVECTOR sum = XMVectorZero();
                float total = 0.0f;
                for (int k = 0; k < 4; ++k)
                {
                    if (weight[k] <= 0.0f || bone[k] < 0) continue;
                    // (a bone the pose does not have is the identity: what the renderer fills the rest of the palette with)
                    const XMVECTOR moved = size_t(bone[k]) < rows.size() ? XMVector3Transform(p, XMLoadFloat4x4(&rows[bone[k]])) : p;
                    sum = XMVectorAdd(sum, XMVectorScale(moved, weight[k]));
                    total += weight[k];
                }
                XMStoreFloat3(&at[i], total > 1e-4f ? XMVectorScale(sum, 1.0f / total) : p);
            }
            std::vector<MeshBvh::Triangle> triangles;
            triangles.reserve(bind.triangles.size());
            for (const MeshBvh::Corners& t : bind.triangles) triangles.push_back({ at[t.a], at[t.b], at[t.c], t.submesh });
            return MeshBvh::Build(std::move(triangles));
        }

        bool SamePose(const std::vector<XMFLOAT4X4>& a, const std::vector<XMFLOAT4X4>& b)
        {
            return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(XMFLOAT4X4)) == 0);
        }

        // Where a ray meets one mesh, and what to snap in.
        struct Surface
        {
            Entity entity;
            std::shared_ptr<const MeshBvh> tree;
            XMFLOAT4X4 world{};
            bool lagging = false;
        };
    }

    // One animated model's triangles in the pose it was last asked about.
    struct SurfaceProbe::Posed
    {
        struct Tree
        {
            std::mutex mutex;
            bool ready = false;
            std::shared_ptr<const MeshBvh> tree;
        };

        std::weak_ptr<MeshResource> mesh;
        std::shared_ptr<const BindMesh> bind;
        std::vector<XMFLOAT4X4> pose;                        // the pose 'tree' is of
        std::shared_ptr<Tree> tree;
        std::shared_ptr<const MeshBvh> finished;             // the last one that was ready

        // The tree of 'now', or ('lagging') of a pose a moment ago. Null: there is none yet.
        std::shared_ptr<const MeshBvh> Of(const std::shared_ptr<MeshResource>& resource, const std::vector<XMFLOAT4X4>& now, bool wait,
                                          const std::string& name, bool& lagging)
        {
            lagging = false;
            if (mesh.lock() != resource)
            {
                mesh = resource;
                bind = ReadBindMesh(*resource);
                tree.reset();
                finished.reset();
            }
            if (bind->triangles.empty() || bind->bones.size() != bind->positions.size() || bind->weights.size() != bind->positions.size()) return nullptr;

            bool building = false;
            if (tree)
            {
                std::lock_guard<std::mutex> lock(tree->mutex);
                if (tree->ready) finished = tree->tree;
                if (tree->ready && SamePose(pose, now)) return finished;
                building = !tree->ready;
            }
            if (wait || bind->triangles.size() < kInlineTriangles)
            {
                pose = now;
                tree = std::make_shared<Tree>();
                tree->tree = BuildPosed(*bind, now);
                tree->ready = true;
                return finished = tree->tree;
            }
            lagging = finished != nullptr;
            if (building) return finished;                                         // one at a time
            pose = now;
            tree = std::make_shared<Tree>();
            JobSystem::Get().Submit([slot = tree, from = bind, now, 
                                      busy = finished ? nullptr : BusyWork::Start("Preparing " + name + " for measuring")]() mutable
            {
                std::shared_ptr<const MeshBvh> built = BuildPosed(*from, now);
                busy.reset();
                std::lock_guard<std::mutex> lock(slot->mutex);
                slot->tree = std::move(built);
                slot->ready = true;
            });
            return finished;
        }
    };

    SurfaceProbe::SurfaceProbe() = default;
    SurfaceProbe::~SurfaceProbe() = default;
    SurfaceProbe::SurfaceProbe(SurfaceProbe&&) noexcept = default;
    SurfaceProbe& SurfaceProbe::operator=(SurfaceProbe&&) noexcept = default;

    void SurfaceProbe::Clear() { m_Posed.clear(); }

    SurfaceProbe::Answer SurfaceProbe::Under(Scene& scene, const Ray& ray, bool snapToVertex, bool wait, Point& point)
    {
        entt::registry& reg = scene.Registry();
        const XMVECTOR origin = ray.Origin, direction = XMVector3Normalize(ray.Direction);

        // ---- what stands still: the picking, animated models left out
        PickResult still = ScenePicking::Raycast(scene, Ray(origin, direction), PickFilter::Visible,
                                                       [&](entt::entity e) { return !reg.all_of<SkinnedMeshComponent>(e); }, wait);
        float best = still ? still.distance : FLT_MAX;
        bool exact = !still || still.exact;
        Surface surface;
        if (still && still.exact && snapToVertex && still.entity.Has<MeshRendererComponent>())
        {
            const MeshRendererComponent& renderer = still.entity.Get<MeshRendererComponent>();
            if (renderer.mesh && renderer.mesh->GetResource())
            {
                surface.tree = renderer.mesh->GetResource()->PrepareBvh();
                surface.world = still.entity.Get<TransformComponent>().world;
            }
        }
        surface.entity = still.entity;

        // ---- the ground, where the picking does not have it (a hole's rim, a terrain with no renderer)
        TerrainHit ground;
        TerrainQuery::Filter filter;
        filter.throughHoles = true;
        XMFLOAT3 o, d;
        XMStoreFloat3(&o, origin);
        XMStoreFloat3(&d, direction);
        if (TerrainQuery::Raycast(scene, o, d, ground, 1.0e9f, filter) && ground.distance < best)
        {
            best = ground.distance;
            exact = true;
            surface = Surface{};
        }

        // ---- animated models, in the pose they stand in
        for (auto it = m_Posed.begin(); it != m_Posed.end();)
            it = reg.valid(it->first) && reg.all_of<SkinnedMeshComponent, MeshRendererComponent>(it->first) ? std::next(it) : m_Posed.erase(it);
        for (auto [e, transform, renderer] : reg.view<TransformComponent, MeshRendererComponent, SkinnedMeshComponent>().each())
        {
            Entity entity = scene.Wrap(e);
            if (!renderer.visible || !renderer.mesh || !renderer.mesh->GetResource() || EditorFlags::IsHidden(scene, entity)) continue;
            const std::shared_ptr<MeshResource> resource = renderer.mesh->GetResource();
            if (!resource->IsValid() || !resource->GetVertexData()) continue;

            // as it is drawn (SceneExtraction): with the bones of the Animator above it and in that one's place; without, by itself
            const entt::entity owner = AnimationSystem::FindAnimatorEntity(scene, e);
            const AnimatorRuntime* animator = owner == entt::null ? nullptr : &RuntimeOf<AnimatorComponent>(std::as_const(reg), owner);
            const bool posed = animator && !animator->boneMatrices.empty() && reg.all_of<TransformComponent>(owner);
            const XMMATRIX world = posed ? reg.get<TransformComponent>(owner).World() : transform.World();
            XMVECTOR determinant;
            const XMMATRIX inverse = XMMatrixInverse(&determinant, world);
            if (std::fabs(XMVectorGetX(determinant)) < 1e-18f) continue;
            const XMVECTOR from = XMVector3Transform(origin, inverse), along = XMVector3TransformNormal(direction, inverse);

            // its box (over all its clips) with room to spare says whether it is worth preparing: a pose may reach out of it
            float entry = 0.0f;
            {
                const BoundingBox& box = resource->GetBoundingBox();
                const XMVECTOR lo = XMLoadFloat3(&box.min), hi = XMLoadFloat3(&box.max);
                const XMVECTOR room = XMVectorScale(XMVectorSubtract(hi, lo), 0.5f);
                const XMVECTOR one = XMVectorDivide(XMVectorSubtract(XMVectorSubtract(lo, room), from), along);
                const XMVECTOR two = XMVectorDivide(XMVectorSubtract(XMVectorAdd(hi, room), from), along);
                XMFLOAT3 n, f;
                XMStoreFloat3(&n, XMVectorMin(one, two));
                XMStoreFloat3(&f, XMVectorMax(one, two));
                entry = std::fmax(std::fmax(n.x, n.y), std::fmax(n.z, 0.0f));          // (fmax passes over the NaN of 0 / 0)
                if (entry > std::fmin(std::fmin(f.x, f.y), f.z) || entry >= best) continue;
            }

            std::shared_ptr<const MeshBvh> tree;
            bool lagging = false;
            if (posed)
            {
                std::unique_ptr<Posed>& kept = m_Posed[e];
                if (!kept) kept = std::make_unique<Posed>();
                tree = kept->Of(resource, animator->boneMatrices, wait, resource->GetName().empty() ? std::string("a model") : resource->GetName(), lagging);
            }
            else
                tree = wait ? resource->GetBvh() : resource->PrepareBvh();
            if (!tree)
            {
                if (!wait) { best = entry; exact = false; }                           // (something nearer may still be found exactly)
                continue;
            }

            const std::vector<uint8_t> sides = ScenePicking::DrawnSides(renderer, XMVectorGetX(determinant) < 0.0f);
            MeshBvh::Hit hit;
            if (!tree->Raycast(from, along, best, sides.data(), sides.size(), hit)) continue;
            best = hit.t;
            exact = true;
            surface.entity = entity;
            surface.tree = tree;
            surface.lagging = lagging;
            XMStoreFloat4x4(&surface.world, world);
        }

        if (best == FLT_MAX) return Answer::Nothing;
        if (!exact) return Answer::Working;
        const XMVECTOR at = XMVectorAdd(origin, XMVectorScale(direction, best));
        XMStoreFloat3(&point.position, at);
        point.entity = surface.entity;
        point.onVertex = false;
        point.lagging = surface.lagging;
        if (snapToVertex && surface.tree)
        {
            const XMMATRIX world = XMLoadFloat4x4(&surface.world);
            XMVECTOR determinant;
            const XMVECTOR along = XMVector3TransformNormal(direction, XMMatrixInverse(&determinant, world));
            const std::vector<uint8_t> sides = ScenePicking::DrawnSides(surface.entity.Get<MeshRendererComponent>(), XMVectorGetX(determinant) < 0.0f);
            XMFLOAT3 corner;
            if (surface.tree->NearestCorner(at, world, along, sides.data(), sides.size(), corner))
            {
                XMStoreFloat3(&point.position, XMVector3TransformCoord(XMLoadFloat3(&corner), world));
                point.onVertex = true;
            }
        }
        return Answer::Found;
    }
}
