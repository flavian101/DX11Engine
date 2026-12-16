#include "dxpch.h"
#include "EntityBounds.h"
#include "scene/EditorFlags.h"
#include "resources/mesh/Mesh.h"
#include "scene/terrain/Heightfield.h"
#include "ViewportMath.h"

namespace DXEngine
{
    EntityBounds ComputeEntityBounds(Entity entity)
    {
        using namespace DirectX;
        EntityBounds out;
        if (!entity.IsValid() || !entity.Has<TransformComponent>())
            return out;

        const TransformComponent& t = entity.Get<TransformComponent>();
        out.center = t.WorldPosition();

        const MeshRendererComponent* mr = entity.TryGet<MeshRendererComponent>();
        const TerrainComponent* terrain = entity.TryGet<TerrainComponent>();
        const bool drawsChunks = terrain && terrain->heightfield && (!mr || !mr->mesh);
        if (!drawsChunks && (!mr || !mr->mesh))
            return out;                           // no mesh: a marker at the position

        BoundingBox terrainBox;
        if (drawsChunks)
        {
            // the ground's own box: its extent in x / z, and the lowest and highest chunk in y
            const Heightfield& ground = *terrain->heightfield;
            float lowest = 0.0f, highest = 0.0f;
            ground.RangeIn(0, 0, ground.Columns() - 1, ground.Rows() - 1, lowest, highest);
            if (highest - lowest < 0.1f) highest = lowest + 0.1f;                // a flat ground still has a box to select
            terrainBox.min = XMFLOAT3(-ground.Width() * 0.5f, lowest, -ground.Depth() * 0.5f);
            terrainBox.max = XMFLOAT3(ground.Width() * 0.5f, highest, ground.Depth() * 0.5f);
        }
        const BoundingBox& box = drawsChunks ? terrainBox : mr->mesh->GetBoundingBox();
        const XMMATRIX world = t.World();
        XMVECTOR sum = XMVectorZero();
        for (int i = 0; i < 8; ++i)
        {
            const XMVECTOR local = XMVectorSet((i & 1) ? box.max.x : box.min.x,
                                               (i & 2) ? box.max.y : box.min.y,
                                               (i & 4) ? box.max.z : box.min.z, 1.0f);
            const XMVECTOR w = XMVector3TransformCoord(local, world);
            XMStoreFloat3(&out.corners[i], w);
            sum += w;
        }
        XMStoreFloat3(&out.center, sum / 8.0f);

        float r2 = 0.0f;
        const XMVECTOR c = XMLoadFloat3(&out.center);
        for (const XMFLOAT3& p : out.corners)
            r2 = std::max(r2, XMVectorGetX(XMVector3LengthSq(XMLoadFloat3(&p) - c)));
        out.radius = std::max(std::sqrt(r2), 0.05f);
        out.hasBox = true;
        return out;
    }

    EntityBounds ComputeSelectionBounds(const std::vector<Entity>& entities)
    {
        using namespace DirectX;
        std::vector<XMFLOAT3> points;
        for (const Entity& e : entities)
        {
            if (!e.IsValid() || !e.Has<TransformComponent>()) continue;
            const EntityBounds b = ComputeEntityBounds(e);
            if (b.hasBox) points.insert(points.end(), b.corners, b.corners + 8);
            else          points.push_back(b.center);
        }

        EntityBounds out;
        if (points.empty()) return out;
        XMFLOAT3 lo = points[0], hi = points[0];
        for (const XMFLOAT3& p : points)
        {
            lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
            hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
        }
        out.center = { (lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f };
        float r2 = 0.0f;
        for (const XMFLOAT3& p : points)
        {
            const float dx = p.x - out.center.x, dy = p.y - out.center.y, dz = p.z - out.center.z;
            r2 = std::max(r2, dx * dx + dy * dy + dz * dz);
        }
        out.radius = std::max(std::sqrt(r2), 0.05f);
        return out;
    }

    std::vector<Entity> EntitiesInRect(Scene& scene, const DirectX::XMFLOAT4X4& view, const DirectX::XMFLOAT4X4& projection,
                                       float width, float height, float x0, float y0, float x1, float y1)
    {
        std::vector<Entity> out;
        const float minX = std::min(x0, x1), maxX = std::max(x0, x1), minY = std::min(y0, y1), maxY = std::max(y0, y1);
        for (auto [id, transform] : scene.Registry().view<TransformComponent>().each())
        {
            Entity e = scene.Wrap(id);
            if (e.Has<SkyboxComponent>()) continue;
            if (EditorFlags::IsHidden(scene, e) || EditorFlags::IsLocked(scene, e)) continue;   // not drawn, or not to be picked
            const EntityBounds b = ComputeEntityBounds(e);
            DirectX::XMFLOAT2 s;
            if (!ViewportMath::ProjectToViewport(b.center, view, projection, width, height, s)) continue;    // behind the camera
            if (s.x >= minX && s.x <= maxX && s.y >= minY && s.y <= maxY) out.push_back(e);
        }
        return out;
    }
}

namespace DXEngine
{
    bool ComputeSubtreeBox(Entity entity, DirectX::XMFLOAT3& min, DirectX::XMFLOAT3& max)
    {
        if (!entity.IsValid() || !entity.GetScene()) return false;
        Scene& scene = *entity.GetScene();
        bool any = false;
        std::vector<Entity> pending{ entity };
        while (!pending.empty())
        {
            const Entity e = pending.back();
            pending.pop_back();
            const EntityBounds b = ComputeEntityBounds(e);
            if (b.hasBox)
                for (const DirectX::XMFLOAT3& p : b.corners)
                {
                    if (!any) { min = max = p; any = true; continue; }
                    min = { std::min(min.x, p.x), std::min(min.y, p.y), std::min(min.z, p.z) };
                    max = { std::max(max.x, p.x), std::max(max.y, p.y), std::max(max.z, p.z) };
                }
            for (Entity c = scene.FirstChild(e); c; c = scene.NextSibling(c)) pending.push_back(c);
        }
        return any;
    }
}
