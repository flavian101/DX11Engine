#include "dxpch.h"
#include "ScenePicking.h"
#include "EditorFlags.h"
#include "Ray.h"
#include "SceneIndex.h"
#include "scene/scatter/ScatterEditing.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainRaycast.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/mesh/MeshBvh.h"
#include "resources/material/Material.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        using namespace DirectX;

        // A ray in a mesh's own space. The direction is NOT renormalised after the transform: then the parameter t of a point
        // (origin + t * direction) is the same number in local and in world space, so distances from different objects compare
        // directly and a hit's t is its world distance.
        struct LocalRay
        {
            XMVECTOR origin;
            XMVECTOR direction;
        };

        // Slab test against a box. Returns the distance at which the ray enters (0 when it starts inside), or a negative number for
        // a miss. A box with no thickness (a flat plane) still counts: it is padded a little.
        float EnterBox(const LocalRay& ray, const XMFLOAT3& boxMin, const XMFLOAT3& boxMax)
        {
            if (boxMin.x > boxMax.x || boxMin.y > boxMax.y || boxMin.z > boxMax.z) return -1.0f;   // an empty / never-expanded box

            const float o[3] = { XMVectorGetX(ray.origin), XMVectorGetY(ray.origin), XMVectorGetZ(ray.origin) };
            const float d[3] = { XMVectorGetX(ray.direction), XMVectorGetY(ray.direction), XMVectorGetZ(ray.direction) };
            const float lo[3] = { boxMin.x, boxMin.y, boxMin.z };
            const float hi[3] = { boxMax.x, boxMax.y, boxMax.z };

            float tNear = 0.0f, tFar = FLT_MAX;
            for (int a = 0; a < 3; ++a)
            {
                const float pad = 1e-4f * (hi[a] - lo[a]) + 1e-5f;
                const float mn = lo[a] - pad, mx = hi[a] + pad;
                if (std::fabs(d[a]) < 1e-12f)
                {
                    if (o[a] < mn || o[a] > mx) return -1.0f;        // parallel to this slab and outside it
                    continue;
                }
                float t0 = (mn - o[a]) / d[a], t1 = (mx - o[a]) / d[a];
                if (t0 > t1) std::swap(t0, t1);
                tNear = std::max(tNear, t0);
                tFar  = std::min(tFar, t1);
                if (tNear > tFar) return -1.0f;
            }
            return tNear;
        }

        enum class Facing { Any, FrontOnly, BackOnly };

        // The faces the renderer draws for a cull mode (D3D default winding, FrontCounterClockwise = false, in the engine's
        // left-handed space: a triangle faces the viewer when cross(v1 - v0, v2 - v0) points against the ray).
        Facing FacingFor(RHI::CullMode cull)
        {
            switch (cull)
            {
            case RHI::CullMode::Back:  return Facing::FrontOnly;
            case RHI::CullMode::Front: return Facing::BackOnly;
            default:                   return Facing::Any;
            }
        }

        struct Candidate
        {
            entt::entity entity;
            float entry;                 // where the ray enters the entity's box
        };
    }

    namespace ScenePicking
    {
        std::vector<uint8_t> DrawnSides(const MeshRendererComponent& renderer, bool mirrored)
        {
            if (!renderer.mesh || !renderer.mesh->GetResource()) return {};
            std::vector<uint8_t> sides(std::max<size_t>(1, renderer.mesh->GetResource()->GetSubMeshCount()));
            for (size_t si = 0; si < sides.size(); ++si)
            {
                // the material the renderer draws a submesh with: the entity's own, else the mesh's (as SceneExtraction resolves it)
                const auto& material = (si < renderer.materials.size() && renderer.materials[si]) ? renderer.materials[si]
                                                                                                  : renderer.mesh->GetMaterial(si);
                const Facing f = FacingFor(material ? material->GetCullMode() : RHI::CullMode::Back);
                // (the curtains and the mist of a waterfall: what is seen through them can be clicked. The river's own surface is there as well)
                if (material && material->GetShadingModel() == ShadingModel::Waterfall) { sides[si] = 0; continue; }
                sides[si] = f == Facing::Any ? 3 : (f == Facing::FrontOnly) != mirrored ? 1 : 2;
            }
            return sides;
        }

        static PickResult Cast(Scene& scene, const SceneIndex& index, const Ray& worldRay, PickFilter filter, const std::function<bool(entt::entity)>& accept,
                               bool waitForTriangles)
        {
            const auto skip = [&](entt::entity e)
            {
                if (accept && !accept(e)) return true;
                const Entity entity = scene.Wrap(e);
                return EditorFlags::IsHidden(scene, entity) || (filter == PickFilter::Selectable && EditorFlags::IsLocked(scene, entity));
            };
            // the hit's normal in the world: a direction of the object's own space through the inverse transpose, made a unit, facing the ray
            const auto worldNormal = [](FXMVECTOR local, CXMMATRIX inverse, FXMVECTOR rayDirection)
            {
                XMVECTOR n = XMVector3Normalize(XMVector3TransformNormal(local, XMMatrixTranspose(inverse)));
                if (XMVectorGetX(XMVector3Dot(n, rayDirection)) > 0.0f) n = XMVectorNegate(n);
                return n;
            };
            XMVECTOR bestNormal = XMVectorNegate(XMVector3Normalize(worldRay.Direction));
            PickResult best;
            entt::registry& reg = scene.Registry();

            const XMVECTOR direction = XMVector3Normalize(worldRay.Direction);

            // ---- 1. broad phase: of what the ray may meet at all (the index), against each mesh's own box, in the mesh's own space ----
            std::vector<Candidate> candidates;
            FoundInScene found;
            std::vector<entt::entity> entities;
            index.Find(worldRay, found);
            index.List(found, entities);
            for (const entt::entity entity : entities)
            {
                const auto [transform, renderer] = reg.get<TransformComponent, MeshRendererComponent>(entity);
                if (!renderer.visible || !renderer.mesh || !renderer.mesh->GetResource()) continue;
                if (skip(entity)) continue;
                if (reg.all_of<SkyboxComponent>(entity)) continue;
                const MeshResource& resource = *renderer.mesh->GetResource();
                if (!resource.IsValid()) continue;

                const XMMATRIX world = transform.World();
                XMVECTOR determinant;
                const XMMATRIX inverse = XMMatrixInverse(&determinant, world);
                if (std::fabs(XMVectorGetX(determinant)) < 1e-18f) continue;      // a collapsed object (scale 0) cannot be clicked

                const LocalRay local{ XMVector3Transform(worldRay.Origin, inverse), XMVector3TransformNormal(direction, inverse) };
                const BoundingBox& box = resource.GetBoundingBox();
                const float entry = EnterBox(local, box.min, box.max);
                if (entry >= 0.0f) candidates.push_back({ entity, entry });
            }
            std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.entry < b.entry; });

            // ---- 2. narrow phase: nearest box first; a candidate whose box starts beyond the best hit cannot beat it ----
            for (const Candidate& c : candidates)
            {
                if (c.entry >= best.distance) break;

                const TransformComponent& transform = reg.get<TransformComponent>(c.entity);
                const MeshRendererComponent& renderer = reg.get<MeshRendererComponent>(c.entity);
                const MeshResource& resource = *renderer.mesh->GetResource();

                float hit = -1.0f;
                bool onTriangles = true;
                uint32_t submesh = 0;
                bool part = false;
                XMVECTOR hitNormal = XMVectorNegate(direction);                          // (a box hit: against the ray)
                const bool exact = !reg.all_of<SkinnedMeshComponent>(c.entity)           // bind pose != the animated picture
                                && resource.GetVertexData() && resource.GetVertexData()->GetVertexCount() > 0
                                && resource.GetVertexData()->GetLayout().HasAttribute(RHI::VertexAttributeType::Position);
                if (!exact)
                {
                    hit = c.entry;                                                        // the box is all there is to test
                }
                else
                {
                    const XMMATRIX world = transform.World();
                    XMVECTOR determinant;
                    const XMMATRIX inverse = XMMatrixInverse(&determinant, world);
                    const bool mirrored = XMVectorGetX(determinant) < 0.0f;
                    const LocalRay local{ XMVector3Transform(worldRay.Origin, inverse), XMVector3TransformNormal(direction, inverse) };

                    // the mesh's triangles sorted into boxes (MeshBvh, built the first time): a ray opens a few dozen boxes, not every
                    // triangle. A big mesh's is built on a worker: until it is there, its box is what the ray meets (as for a skinned
                    // mesh), so the cursor passing over a model of a million triangles never stops the editor.
                    // Which sides of each submesh may be hit: what the renderer draws of it (a negative scale flips the winding).
                    const std::shared_ptr<const MeshBvh> bvh = waitForTriangles ? resource.GetBvh() : resource.PrepareBvh();
                    if (!bvh && resource.IsBvhBuilding()) { hit = c.entry; onTriangles = false; }
                    const std::vector<uint8_t> sides = DrawnSides(renderer, mirrored);
                    MeshBvh::Hit h;
                    if (bvh && bvh->Raycast(local.origin, local.direction, best.distance, sides.data(), sides.size(), h))
                    {
                        hit = h.t;
                        const MeshBvh::Triangle& tri = bvh->TriangleAt(h.triangle);
                        submesh = tri.submesh;
                        part = true;
                        const XMVECTOR a = XMLoadFloat3(&tri.a);
                        hitNormal = worldNormal(XMVector3Cross(XMLoadFloat3(&tri.b) - a, XMLoadFloat3(&tri.c) - a), inverse, direction);
                    }
                }

                if (hit >= 0.0f && hit < best.distance)
                {
                    best.entity = scene.Wrap(c.entity);
                    best.distance = hit;
                    best.exact = onTriangles;
                    best.submesh = submesh;
                    best.part = part;
                    bestNormal = hitNormal;
                }
            }

            // ---- 3. terrain: the ground is tested as a surface (its heights), not as the triangles of 256 chunk meshes. A terrain with a
            // mesh of its own set on purpose was handled above.
            for (auto [entity, transform, renderer, terrain] : reg.view<TransformComponent, MeshRendererComponent, TerrainComponent>().each())
            {
                if (!renderer.visible || renderer.mesh || !terrain.heightfield) continue;
                if (skip(entity)) continue;
                XMVECTOR determinant;
                const XMMATRIX inverse = XMMatrixInverse(&determinant, transform.World());
                if (std::fabs(XMVectorGetX(determinant)) < 1e-18f) continue;
                const XMVECTOR o = XMVector3Transform(worldRay.Origin, inverse), d = XMVector3TransformNormal(direction, inverse);
                float t;
                if (TerrainRaycast::Cast(*terrain.heightfield, XMVectorGetX(o), XMVectorGetY(o), XMVectorGetZ(o),
                                         XMVectorGetX(d), XMVectorGetY(d), XMVectorGetZ(d), best.distance, t, true) && t < best.distance)
                {
                    best.entity = scene.Wrap(entity);
                    best.distance = t;
                    best.exact = true;
                    const XMVECTOR at = o + d * t;                                      // (the cast's t is along d as given: the world ray's)
                    float nx, ny, nz;
                    terrain.heightfield->NormalAt(XMVectorGetX(at), XMVectorGetZ(at), nx, ny, nz);
                    bestNormal = worldNormal(XMVectorSet(nx, ny, nz, 0.0f), inverse, direction);
                }
                // the rock on its steep ground
                if (const std::shared_ptr<const CliffSkin> skin = RuntimeOf<CliffsComponent>(std::as_const(reg), entity).skin)
                {
                    XMFLOAT3 origin, along, normal;
                    XMStoreFloat3(&origin, o);
                    XMStoreFloat3(&along, d);
                    if (skin->Raycast(origin, along, best.distance, waitForTriangles, t, normal) && t < best.distance)
                    {
                        best.entity = scene.Wrap(entity);
                        best.distance = t;
                        best.exact = true;
                        bestNormal = worldNormal(XMLoadFloat3(&normal), inverse, direction);
                    }
                }
            }
            // ---- 4. scattered things, which are no entities
            const auto passOver = [&](entt::entity e)              // a Scatter, or what its things stand on
            {
                if (!reg.valid(e)) return true;
                return reg.any_of<ScatterComponent, WaterComponent>(e) ? skip(e) : EditorFlags::IsHidden(scene, scene.Wrap(e));
            };
            if (const ScatterEditing::Hit h = ScatterEditing::Raycast(scene, worldRay, best.distance, passOver, waitForTriangles, true))
            {
                best.entity = h.scatter;
                best.thing = h.thing;
                best.distance = h.distance;
                best.exact = true;
                bestNormal = XMLoadFloat3(&h.normal);
            }
            if (best)
            {
                XMStoreFloat3(&best.point, worldRay.Origin + direction * best.distance);
                XMStoreFloat3(&best.normal, bestNormal);
            }
            return best;
        }

        PickResult Raycast(Scene& scene, const Ray& worldRay, PickFilter filter, const std::function<bool(entt::entity)>& accept, bool waitForTriangles)
        {
            return Cast(scene, SceneIndex::UpToDate(scene), worldRay, filter, accept, waitForTriangles);
        }

        PickResult Pick(Scene& scene, const Camera& camera, float screenX, float screenY, int screenWidth, int screenHeight, float tolerancePixels, PickFilter filter)
        {
            const SceneIndex& index = SceneIndex::UpToDate(scene);          // (once for all the rays)
            PickResult hit = Cast(scene, index, RayIntersection::ProjectRay(camera, screenX, screenY, screenWidth, screenHeight), filter, {}, false);
            if (hit || tolerancePixels <= 0.0f) return hit;

            // Nothing under the cursor itself: look on three rings around it, nearest ring first (16 rays on the outer one: a
            // one-pixel-wide object cannot slip between them). The first ring that finds anything decides, and the object nearest
            // to the camera on that ring wins (what is closest is what the user most likely meant).
            const int samples[3] = { 8, 12, 16 };
            for (int r = 0; r < 3; ++r)
            {
                const float radius = tolerancePixels * float(r + 1) / 3.0f;
                PickResult ring;
                for (int k = 0; k < samples[r]; ++k)
                {
                    const float angle = 6.2831853f * (float(k) + 0.5f * float(r)) / float(samples[r]);
                    const PickResult hitOnRing = Cast(scene, index, RayIntersection::ProjectRay(camera, screenX + radius * std::cos(angle),
                                                                                               screenY + radius * std::sin(angle), screenWidth, screenHeight), filter, {}, false);
                    if (hitOnRing && (!ring || hitOnRing.distance < ring.distance)) ring = hitOnRing;
                }
                if (ring) return ring;
            }
            return hit;
        }
    }
}
