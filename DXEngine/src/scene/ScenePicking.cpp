#include "dxpch.h"
#include "ScenePicking.h"
#include "EditorFlags.h"
#include "Ray.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainRaycast.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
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

        // Moller-Trumbore. Returns the distance t (same parameter as the local ray's) or a negative number.
        float HitTriangle(const LocalRay& ray, FXMVECTOR v0, FXMVECTOR v1, FXMVECTOR v2, Facing facing, bool mirrored)
        {
            const XMVECTOR e1 = v1 - v0, e2 = v2 - v0;
            const XMVECTOR h = XMVector3Cross(ray.direction, e2);
            const float a = XMVectorGetX(XMVector3Dot(e1, h));
            if (std::fabs(a) < 1e-14f) return -1.0f;                 // parallel to the triangle (or degenerate)

            if (facing != Facing::Any)
            {
                // a > 0 <=> dot(cross(e1, e2), direction) < 0 <=> the triangle faces the viewer (before any mirroring)
                bool front = a > 0.0f;
                if (mirrored) front = !front;                        // a negative scale flips the winding
                if ((facing == Facing::FrontOnly) != front) return -1.0f;
            }

            const float f = 1.0f / a;
            const XMVECTOR s = ray.origin - v0;
            // A hair of slack on the edges: a click that lands exactly on the edge two triangles share (the diagonal through the middle
            // of every quad) must hit one of them, and with exact bounds rounding can reject both.
            constexpr float kEdge = 1e-5f;
            const float u = f * XMVectorGetX(XMVector3Dot(s, h));
            if (u < -kEdge || u > 1.0f + kEdge) return -1.0f;
            const XMVECTOR q = XMVector3Cross(s, e1);
            const float v = f * XMVectorGetX(XMVector3Dot(ray.direction, q));
            if (v < -kEdge || u + v > 1.0f + kEdge) return -1.0f;
            const float t = f * XMVectorGetX(XMVector3Dot(e2, q));
            return t > 1e-6f ? t : -1.0f;
        }

        // The nearest triangle of one index range [first, first + count), or a negative number.
        float NearestTriangle(const MeshResource& mesh, uint32_t first, uint32_t count, const LocalRay& ray, Facing facing, bool mirrored,
                              XMVECTOR* normal = nullptr)
        {
            const VertexData* vertices = mesh.GetVertexData();
            const IndexData* indices = mesh.GetIndexData();
            const size_t vertexCount = vertices->GetVertexCount();
            float best = -1.0f;

            auto position = [&](size_t i)
            {
                const XMFLOAT3 p = vertices->GetAttribute<XMFLOAT3>(i, RHI::VertexAttributeType::Position);
                return XMLoadFloat3(&p);
            };
            auto consider = [&](size_t i0, size_t i1, size_t i2)
            {
                if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount) return;
                const XMVECTOR p0 = position(i0), p1 = position(i1), p2 = position(i2);
                const float t = HitTriangle(ray, p0, p1, p2, facing, mirrored);
                if (t >= 0.0f && (best < 0.0f || t < best))
                {
                    best = t;
                    if (normal) *normal = XMVector3Cross(p1 - p0, p2 - p0);          // (its own space; made a unit and turned later)
                }
            };

            if (indices && indices->GetIndexCount() > 0)
            {
                const size_t end = std::min<size_t>(size_t(first) + count, indices->GetIndexCount());
                for (size_t i = first; i + 2 < end; i += 3)
                    consider(indices->GetIndex(i), indices->GetIndex(i + 1), indices->GetIndex(i + 2));
            }
            else
            {
                const size_t end = std::min<size_t>(size_t(first) + count, vertexCount);
                for (size_t i = first; i + 2 < end; i += 3)
                    consider(i, i + 1, i + 2);
            }
            return best;
        }

        struct Candidate
        {
            entt::entity entity;
            float entry;                 // where the ray enters the entity's box
        };
    }

    namespace ScenePicking
    {
        PickResult Raycast(Scene& scene, const Ray& worldRay, PickFilter filter, const std::function<bool(entt::entity)>& accept)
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

            // ---- 1. broad phase: the ray against each mesh's own box, in the mesh's own space ----
            std::vector<Candidate> candidates;
            for (auto [entity, transform, renderer] : reg.view<TransformComponent, MeshRendererComponent>().each())
            {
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
            std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.entry < b.entry; });

            // ---- 2. narrow phase: nearest box first; a candidate whose box starts beyond the best hit cannot beat it ----
            for (const Candidate& c : candidates)
            {
                if (c.entry >= best.distance) break;

                const TransformComponent& transform = reg.get<TransformComponent>(c.entity);
                const MeshRendererComponent& renderer = reg.get<MeshRendererComponent>(c.entity);
                const MeshResource& resource = *renderer.mesh->GetResource();

                float hit = -1.0f;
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

                    // the material the renderer draws a submesh with: the entity's own, else the mesh's (as SceneExtraction resolves it)
                    auto cullOf = [&](size_t si)
                    {
                        const auto& material = (si < renderer.materials.size() && renderer.materials[si]) ? renderer.materials[si]
                                                                                                          : renderer.mesh->GetMaterial(si);
                        return FacingFor(material ? material->GetCullMode() : RHI::CullMode::Back);
                    };

                    const size_t submeshCount = resource.GetSubMeshCount();
                    if (submeshCount == 0)
                    {
                        const IndexData* indices = resource.GetIndexData();
                        const uint32_t count = indices && indices->GetIndexCount() > 0 ? uint32_t(resource.GetBaseIndexCount())
                                                                                        : uint32_t(resource.GetVertexData()->GetVertexCount());
                        XMVECTOR n;
                        hit = NearestTriangle(resource, 0, count, local, cullOf(0), mirrored, &n);
                        if (hit >= 0.0f) hitNormal = worldNormal(n, inverse, direction);
                    }
                    else
                    {
                        for (size_t si = 0; si < submeshCount; ++si)
                        {
                            const SubMesh& sm = resource.GetSubMesh(si);
                            // the submesh's own box first: a model of many parts only has its triangles tested where the ray passes
                            const float entry = EnterBox(local, sm.bounds.min, sm.bounds.max);
                            const bool boundsKnown = sm.bounds.min.x <= sm.bounds.max.x;
                            if (boundsKnown && (entry < 0.0f || (hit >= 0.0f && entry >= hit))) continue;

                            XMVECTOR n;
                            const float t = NearestTriangle(resource, sm.indexStart, sm.indexCount, local, cullOf(si), mirrored, &n);
                            if (t >= 0.0f && (hit < 0.0f || t < hit)) { hit = t; hitNormal = worldNormal(n, inverse, direction); }
                        }
                    }
                }

                if (hit >= 0.0f && hit < best.distance)
                {
                    best.entity = scene.Wrap(c.entity);
                    best.distance = hit;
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
                    const XMVECTOR at = o + d * t;                                      // (the cast's t is along d as given: the world ray's)
                    float nx, ny, nz;
                    terrain.heightfield->NormalAt(XMVectorGetX(at), XMVectorGetZ(at), nx, ny, nz);
                    bestNormal = worldNormal(XMVectorSet(nx, ny, nz, 0.0f), inverse, direction);
                }
            }
            if (best)
            {
                XMStoreFloat3(&best.point, worldRay.Origin + direction * best.distance);
                XMStoreFloat3(&best.normal, bestNormal);
            }
            return best;
        }

        PickResult Pick(Scene& scene, const Camera& camera, float screenX, float screenY, int screenWidth, int screenHeight, float tolerancePixels, PickFilter filter)
        {
            PickResult hit = Raycast(scene, RayIntersection::ProjectRay(camera, screenX, screenY, screenWidth, screenHeight), filter);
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
                    const PickResult hitOnRing = Raycast(scene, RayIntersection::ProjectRay(camera, screenX + radius * std::cos(angle),
                                                                                           screenY + radius * std::sin(angle), screenWidth, screenHeight), filter);
                    if (hitOnRing && (!ring || hitOnRing.distance < ring.distance)) ring = hitOnRing;
                }
                if (ring) return ring;
            }
            return hit;
        }
    }
}
