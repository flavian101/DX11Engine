#include "dxpch.h"
#include "ScenePlacement.h"
#include "EntityBounds.h"
#include "SceneEditing.h"
#include "ViewportMath.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/Ray.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

using namespace DirectX;

namespace DXEngine
{
    namespace ScenePlacement
    {
        namespace
        {
            constexpr size_t kMaxPointsPerMesh = 20000;      // more vertices than that: every n-th (the lowest of a big mesh is still found)
            constexpr int kGrid = 12;                        // the cells across a group where its lowest points are looked for

            std::vector<Entity> Movable(Scene& scene, const std::vector<Entity>& entities)
            {
                std::vector<Entity> roots;
                for (Entity e : SceneEditing::Roots(scene, entities))
                    if (e.Has<TransformComponent>() && !e.Has<TerrainComponent>() && !e.Has<SkyboxComponent>()) roots.push_back(e);
                return roots;
            }

            // the world box around the roots and everything below them (the position of one with no mesh)
            void GroupBox(const std::vector<Entity>& roots, XMFLOAT3& lo, XMFLOAT3& hi)
            {
                bool any = false;
                auto grow = [&](const XMFLOAT3& a, const XMFLOAT3& b)
                {
                    if (!any) { lo = a; hi = b; any = true; return; }
                    lo = { std::min(lo.x, a.x), std::min(lo.y, a.y), std::min(lo.z, a.z) };
                    hi = { std::max(hi.x, b.x), std::max(hi.y, b.y), std::max(hi.z, b.z) };
                };
                for (Entity r : roots)
                {
                    XMFLOAT3 a, b;
                    if (ComputeSubtreeBox(r, a, b)) { grow(a, b); continue; }
                    const XMFLOAT4X4& w = r.Get<TransformComponent>().world;
                    const XMFLOAT3 p{ w._41, w._42, w._43 };
                    grow(p, p);
                }
                if (!any) lo = hi = { 0, 0, 0 };
            }

            // the point of the box furthest along 'direction' through its middle: the box's foot when 'direction' is down
            XMVECTOR Foot(const XMFLOAT3& lo, const XMFLOAT3& hi, FXMVECTOR direction)
            {
                const XMVECTOR centre = XMVectorScale(XMVectorAdd(XMLoadFloat3(&lo), XMLoadFloat3(&hi)), 0.5f);
                const XMVECTOR half = XMVectorScale(XMVectorSubtract(XMLoadFloat3(&hi), XMLoadFloat3(&lo)), 0.5f);
                const float reach = XMVectorGetX(XMVector3Dot(XMVectorAbs(direction), half));
                return XMVectorAdd(centre, XMVectorScale(direction, reach));
            }

            // every root's world matrix times 'delta' (row vectors: a point moves by it), then the world matrices brought up to date
            void Move(Scene& scene, const std::vector<Entity>& roots, CXMMATRIX delta)
            {
                for (Entity r : roots)
                {
                    XMFLOAT4X4 world;
                    XMStoreFloat4x4(&world, XMMatrixMultiply(r.Get<TransformComponent>().World(), delta));
                    SceneEditing::ApplyWorldMatrix(scene, r, world);
                }
                TransformSystem::Update(scene);
            }

            void Translate(Scene& scene, const std::vector<Entity>& roots, FXMVECTOR by)
            {
                Move(scene, roots, XMMatrixTranslationFromVector(by));
            }

            // the shortest turn that takes the direction 'from' to 'to' (both need not be units)
            XMVECTOR TurnBetween(FXMVECTOR from, FXMVECTOR to)
            {
                const XMVECTOR a = XMVector3Normalize(from), b = XMVector3Normalize(to);
                const float d = XMVectorGetX(XMVector3Dot(a, b));
                if (d > 0.99999f) return XMQuaternionIdentity();
                if (d < -0.99999f)
                {
                    XMVECTOR axis = XMVector3Cross(a, XMVectorSet(1, 0, 0, 0));
                    if (XMVectorGetX(XMVector3LengthSq(axis)) < 1e-6f) axis = XMVector3Cross(a, XMVectorSet(0, 0, 1, 0));
                    return XMQuaternionRotationAxis(XMVector3Normalize(axis), XM_PI);
                }
                return XMQuaternionRotationAxis(XMVector3Normalize(XMVector3Cross(a, b)), std::acos(d));
            }

            // turns the group about 'around' so that the up of 'reference' becomes 'up'
            void Align(Scene& scene, const std::vector<Entity>& roots, Entity reference, FXMVECTOR up, FXMVECTOR around)
            {
                const XMFLOAT4X4& w = reference.Get<TransformComponent>().world;
                const XMVECTOR current = XMVectorSet(w._21, w._22, w._23, 0.0f);          // the reference's own Y axis, in the world
                if (XMVectorGetX(XMVector3LengthSq(current)) < 1e-12f) return;
                const XMVECTOR turn = TurnBetween(current, up);
                if (XMVector4Equal(turn, XMQuaternionIdentity())) return;
                Move(scene, roots, XMMatrixTranslationFromVector(XMVectorNegate(around)) * XMMatrixRotationQuaternion(turn) *
                                   XMMatrixTranslationFromVector(around));
            }

            void AddMeshPoints(Entity e, std::vector<XMFLOAT3>& out)
            {
                const MeshRendererComponent* renderer = e.TryGet<MeshRendererComponent>();
                if (!renderer || !renderer->mesh || !renderer->mesh->GetResource()) return;
                const MeshResource& resource = *renderer->mesh->GetResource();
                const VertexData* vertices = resource.GetVertexData();
                const bool exact = !e.Has<SkinnedMeshComponent>() && vertices && vertices->GetVertexCount() > 0
                                && vertices->GetLayout().HasAttribute(RHI::VertexAttributeType::Position);
                if (!exact)
                {
                    const EntityBounds b = ComputeEntityBounds(e);
                    if (b.hasBox) out.insert(out.end(), std::begin(b.corners), std::end(b.corners));
                    return;
                }
                const XMMATRIX world = e.Get<TransformComponent>().World();
                const size_t count = vertices->GetVertexCount();
                const size_t step = std::max<size_t>(1, (count + kMaxPointsPerMesh - 1) / kMaxPointsPerMesh);
                for (size_t i = 0; i < count; i += step)
                {
                    const XMFLOAT3 local = vertices->GetAttribute<XMFLOAT3>(i, RHI::VertexAttributeType::Position);
                    XMFLOAT3 p;
                    XMStoreFloat3(&p, XMVector3TransformCoord(XMLoadFloat3(&local), world));
                    out.push_back(p);
                }
            }
        }

        EntitySet Subtrees(Scene& scene, const std::vector<Entity>& entities)
        {
            EntitySet set;
            std::vector<Entity> pending;
            for (const Entity& e : entities)
                if (e.IsValid() && e.GetScene() == &scene) pending.push_back(e);
            while (!pending.empty())
            {
                const Entity e = pending.back();
                pending.pop_back();
                if (!set.insert(e.Id()).second) continue;
                for (Entity c = scene.FirstChild(e); c; c = scene.NextSibling(c)) pending.push_back(c);
            }
            return set;
        }

        PickResult Cast(Scene& scene, const Ray& ray, const EntitySet& ignore)
        {
            entt::registry& registry = scene.Registry();
            return ScenePicking::Raycast(scene, ray, PickFilter::Visible, [&](entt::entity e)
            {
                return !ignore.count(e) && !registry.any_of<WaterComponent, ScatterComponent>(e);
            });
        }

        std::vector<XMFLOAT3> Points(Scene& scene, const std::vector<Entity>& entities)
        {
            std::vector<XMFLOAT3> points;
            for (entt::entity id : Subtrees(scene, entities)) AddMeshPoints(scene.Wrap(id), points);
            if (points.empty())
                for (Entity r : SceneEditing::Roots(scene, entities))
                    if (const TransformComponent* t = r.TryGet<TransformComponent>())
                        points.push_back({ t->world._41, t->world._42, t->world._43 });
            return points;
        }

        bool Clearance(Scene& scene, const std::vector<Entity>& entities, const XMFLOAT3& direction, const EntitySet& ignore,
                       float& distance, XMFLOAT3* normal)
        {
            const std::vector<XMFLOAT3> points = Points(scene, entities);
            if (points.empty()) return false;
            const XMVECTOR down = XMVector3Normalize(XMLoadFloat3(&direction));
            const XMVECTOR up = XMVectorNegate(down);

            // two directions across the travel, and each point's height (along 'up') and place across it
            XMVECTOR across = XMVector3Cross(up, XMVectorSet(0, 0, 1, 0));
            if (XMVectorGetX(XMVector3LengthSq(across)) < 1e-6f) across = XMVector3Cross(up, XMVectorSet(1, 0, 0, 0));
            const XMVECTOR u = XMVector3Normalize(across), v = XMVector3Normalize(XMVector3Cross(up, u));
            float hMin = FLT_MAX, hMax = -FLT_MAX, aMin = FLT_MAX, aMax = -FLT_MAX, bMin = FLT_MAX, bMax = -FLT_MAX;
            for (const XMFLOAT3& p : points)
            {
                const XMVECTOR q = XMLoadFloat3(&p);
                const float h = XMVectorGetX(XMVector3Dot(q, up)), a = XMVectorGetX(XMVector3Dot(q, u)), b = XMVectorGetX(XMVector3Dot(q, v));
                hMin = std::min(hMin, h); hMax = std::max(hMax, h);
                aMin = std::min(aMin, a); aMax = std::max(aMax, a);
                bMin = std::min(bMin, b); bMax = std::max(bMax, b);
            }

            // the lowest point in each cell of a grid across the group: where it can touch first
            const float aSize = std::max(aMax - aMin, 1e-6f), bSize = std::max(bMax - bMin, 1e-6f);
            std::vector<int> lowest(kGrid * kGrid, -1);
            std::vector<float> lowestHeight(kGrid * kGrid, FLT_MAX);
            for (size_t i = 0; i < points.size(); ++i)
            {
                const XMVECTOR q = XMLoadFloat3(&points[i]);
                const float h = XMVectorGetX(XMVector3Dot(q, up));
                const int ca = std::clamp(int((XMVectorGetX(XMVector3Dot(q, u)) - aMin) / aSize * kGrid), 0, kGrid - 1);
                const int cb = std::clamp(int((XMVectorGetX(XMVector3Dot(q, v)) - bMin) / bSize * kGrid), 0, kGrid - 1);
                const int cell = cb * kGrid + ca;
                if (h < lowestHeight[cell]) { lowestHeight[cell] = h; lowest[cell] = int(i); }
            }

            // Each ray starts halfway up the group (a hair higher for a flat one), above the point it stands for: a surface the group is
            // sunk into is found from above, and one over the top half of it (a branch, a table it stands under) is not.
            const float start = (hMin + hMax) * 0.5f + 1e-3f;
            bool found = false;
            float best = FLT_MAX;
            XMVECTOR bestNormal = up;
            for (size_t cell = 0; cell < lowest.size(); ++cell)
            {
                if (lowest[cell] < 0) continue;
                const XMVECTOR p = XMLoadFloat3(&points[size_t(lowest[cell])]);
                const float lift = start - lowestHeight[cell];
                const PickResult hit = Cast(scene, Ray(XMVectorSetW(XMVectorAdd(p, XMVectorScale(up, lift)), 1.0f), down), ignore);
                if (!hit) continue;
                const float gap = hit.distance - lift;
                if (gap < best) { best = gap; bestNormal = XMLoadFloat3(&hit.normal); found = true; }
            }
            if (!found) return false;
            distance = best;
            if (normal) XMStoreFloat3(normal, bestNormal);
            return true;
        }

        size_t Drop(Scene& scene, const std::vector<Entity>& entities, const DropOptions& options)
        {
            TransformSystem::Update(scene);
            std::vector<Entity> roots = Movable(scene, entities);

            // the lowest first: what is above lands on it where it has come to rest
            std::vector<std::pair<float, Entity>> order;
            for (Entity r : roots)
            {
                XMFLOAT3 lo, hi;
                GroupBox({ r }, lo, hi);
                order.push_back({ lo.y, r });
            }
            std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

            const XMFLOAT3 down{ 0.0f, -1.0f, 0.0f };
            size_t moved = 0;
            for (auto [height, root] : order)
            {
                const std::vector<Entity> one{ root };
                const EntitySet ignore = Subtrees(scene, one);
                bool changed = false;
                if (options.align)
                {
                    // the ground under the middle of it decides which way is up
                    XMFLOAT3 lo, hi;
                    GroupBox(one, lo, hi);
                    const XMVECTOR foot = Foot(lo, hi, XMLoadFloat3(&down));
                    const XMVECTOR from = XMVectorSetY(foot, (lo.y + hi.y) * 0.5f + 1e-3f);
                    const PickResult under = Cast(scene, Ray(XMVectorSetW(from, 1.0f), XMLoadFloat3(&down)), ignore);
                    if (under)
                    {
                        const XMFLOAT3 before = root.Get<TransformComponent>().position;
                        const XMFLOAT4 turnBefore = root.Get<TransformComponent>().rotation;
                        Align(scene, one, root, XMLoadFloat3(&under.normal), foot);
                        const TransformComponent& t = root.Get<TransformComponent>();
                        changed = std::memcmp(&before, &t.position, sizeof(before)) != 0 || std::memcmp(&turnBefore, &t.rotation, sizeof(turnBefore)) != 0;
                    }
                }
                float gap;
                if (Clearance(scene, one, down, ignore, gap) && std::fabs(gap) > 1e-5f)
                {
                    Translate(scene, one, XMVectorScale(XMLoadFloat3(&down), gap));
                    changed = true;
                }
                if (changed) ++moved;
            }
            return moved;
        }

        bool PlaceOn(Scene& scene, const std::vector<Entity>& entities, Entity pivot, const PickResult& surface, bool align)
        {
            if (!surface) return false;
            const std::vector<Entity> roots = Movable(scene, entities);
            if (roots.empty()) return false;
            if (!pivot.IsValid() || !pivot.Has<TransformComponent>()) pivot = roots.front();
            const EntitySet ignore = Subtrees(scene, roots);

            const XMVECTOR normal = XMVector3Normalize(XMLoadFloat3(&surface.normal));
            const XMVECTOR point = XMLoadFloat3(&surface.point);
            XMFLOAT3 lo, hi;
            if (align)
            {
                GroupBox(roots, lo, hi);
                Align(scene, roots, pivot, normal, XMVectorScale(XMVectorAdd(XMLoadFloat3(&lo), XMLoadFloat3(&hi)), 0.5f));
            }

            // the way it settles: straight down onto a floor; against the surface when it is a wall or a ceiling, or when it is aligned
            const bool floor = XMVectorGetY(normal) >= 0.5f;
            const XMVECTOR into = align || !floor ? XMVectorNegate(normal) : XMVectorSet(0.0f, -1.0f, 0.0f, 0.0f);
            GroupBox(roots, lo, hi);
            Translate(scene, roots, XMVectorSubtract(point, Foot(lo, hi, into)));

            XMFLOAT3 direction;
            XMStoreFloat3(&direction, into);
            float gap;
            if (Clearance(scene, roots, direction, ignore, gap) && std::fabs(gap) > 1e-5f)
            {
                // a long way: the foot is over the edge of what was hit and the rest is over a drop; it stays where it was put
                const float size = std::max({ hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, 0.01f });
                if (gap < size) Translate(scene, roots, XMVectorScale(into, gap));
            }
            return true;
        }

        bool NearestVertexOnScreen(Entity entity, const XMFLOAT4X4& view, const XMFLOAT4X4& projection, float x, float y, float width,
                                   float height, float mouseX, float mouseY, float maxPixels, XMFLOAT3& vertex)
        {
            if (!entity.IsValid()) return false;
            std::vector<XMFLOAT3> points;
            AddMeshPoints(entity, points);
            float best = maxPixels * maxPixels;
            bool found = false;
            for (const XMFLOAT3& p : points)
            {
                XMFLOAT2 s;
                if (!ViewportMath::ProjectToViewport(p, view, projection, width, height, s)) continue;
                const float dx = x + s.x - mouseX, dy = y + s.y - mouseY, d = dx * dx + dy * dy;
                if (d <= best) { best = d; vertex = p; found = true; }
            }
            return found;
        }

        bool SnapToVertex(Scene& scene, const std::vector<Entity>& entities, const XMFLOAT3& target)
        {
            const std::vector<Entity> roots = Movable(scene, entities);
            if (roots.empty()) return false;
            const std::vector<XMFLOAT3> points = Points(scene, roots);
            const XMVECTOR goal = XMLoadFloat3(&target);
            float best = FLT_MAX;
            XMVECTOR nearest = goal;
            for (const XMFLOAT3& p : points)
            {
                const XMVECTOR q = XMLoadFloat3(&p);
                const float d = XMVectorGetX(XMVector3LengthSq(XMVectorSubtract(q, goal)));
                if (d < best) { best = d; nearest = q; }
            }
            if (best == FLT_MAX || best < 1e-12f) return false;
            Translate(scene, roots, XMVectorSubtract(goal, nearest));
            return true;
        }
    }
}
