#include "dxpch.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/Components.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainRaycast.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::TerrainQuery
{
    using namespace DirectX;

    namespace
    {
        bool Wanted(const Filter& filter, entt::entity id)
        {
            if (!filter.only) return true;
            return std::any_of(filter.only->begin(), filter.only->end(), [id](const Entity& e) { return e.Id() == id; });
        }

        // The world matrix's inverse; false when it has none (a terrain scaled to nothing).
        bool Inverse(const XMFLOAT4X4& world, XMMATRIX& inverse)
        {
            XMVECTOR determinant;
            inverse = XMMatrixInverse(&determinant, XMLoadFloat4x4(&world));
            return std::fabs(XMVectorGetX(determinant)) > 1e-18f;
        }

        // The terrain stands upright: its own x and z axes are horizontal, so a column of the world is a column of the ground.
        bool Upright(const XMFLOAT4X4& w)
        {
            return std::fabs(w._12) < 1e-5f && std::fabs(w._32) < 1e-5f && std::fabs(w._21) < 1e-5f && std::fabs(w._23) < 1e-5f && w._22 > 0.0f;
        }
    }

    bool Raycast(Scene& scene, const XMFLOAT3& origin, const XMFLOAT3& direction, TerrainHit& hit, float maxDistance, const Filter& filter)
    {
        const XMVECTOR dirWorld = XMLoadFloat3(&direction);
        const float length = XMVectorGetX(XMVector3Length(dirWorld));
        if (length < 1e-12f) return false;
        const XMVECTOR d = dirWorld / length;                   // unit: t is in world metres, and the same t in a terrain's space
        const XMVECTOR o = XMLoadFloat3(&origin);

        float nearest = maxDistance;
        bool found = false;
        for (auto [id, terrain, transform] : scene.Registry().view<TerrainComponent, TransformComponent>().each())
        {
            if (!terrain.heightfield || !Wanted(filter, id)) continue;
            XMMATRIX inverse;
            if (!Inverse(transform.world, inverse)) continue;
            const XMVECTOR lo = XMVector3Transform(o, inverse);
            const XMVECTOR ld = XMVector3TransformNormal(d, inverse);
            float t = 0.0f;
            if (!TerrainRaycast::Cast(*terrain.heightfield, XMVectorGetX(lo), XMVectorGetY(lo), XMVectorGetZ(lo),
                                      XMVectorGetX(ld), XMVectorGetY(ld), XMVectorGetZ(ld), nearest, t, filter.throughHoles) || t >= nearest)
                continue;
            nearest = t;
            found = true;
            hit.entity = scene.Wrap(id);
            hit.distance = t;
            XMStoreFloat3(&hit.point, o + d * t);
            XMStoreFloat3(&hit.local, lo + ld * t);
        }
        return found;
    }

    bool HeightAt(Scene& scene, float x, float z, float& height, const Filter& filter, Entity* which)
    {
        float top = 0.0f;
        bool found = false, topIsHole = true;
        for (auto [id, terrain, transform] : scene.Registry().view<TerrainComponent, TransformComponent>().each())
        {
            if (!terrain.heightfield || !Wanted(filter, id)) continue;
            const Heightfield& ground = *terrain.heightfield;
            const XMFLOAT4X4& w = transform.world;
            float h = 0.0f;
            bool hole = false;
            if (Upright(w))
            {
                XMMATRIX inverse;
                if (!Inverse(w, inverse)) continue;
                XMFLOAT3 local;
                XMStoreFloat3(&local, XMVector3Transform(XMVectorSet(x, 0.0f, z, 1.0f), inverse));
                if (std::fabs(local.x) > ground.Width() * 0.5f + 1e-3f || std::fabs(local.z) > ground.Depth() * 0.5f + 1e-3f) continue;
                XMFLOAT3 world;
                XMStoreFloat3(&world, XMVector3Transform(XMVectorSet(local.x, ground.HeightAt(local.x, local.z), local.z, 1.0f), XMLoadFloat4x4(&w)));
                h = world.y;
                hole = ground.HoleAt(local.x, local.z);
            }
            else                                                 // tilted: drop a ray onto this one ground from just above its highest point
            {
                float low = 0.0f, high = 0.0f;
                ground.RangeIn(0, 0, ground.Columns() - 1, ground.Rows() - 1, low, high);
                float top = -1.0e30f;
                for (int corner = 0; corner < 8; ++corner)     // (a start far above would cost the float precision the answer needs)
                {
                    const XMVECTOR p = XMVectorSet((corner & 1 ? 0.5f : -0.5f) * ground.Width(), corner & 2 ? high : low,
                                                   (corner & 4 ? 0.5f : -0.5f) * ground.Depth(), 1.0f);
                    top = std::max(top, XMVectorGetY(XMVector3Transform(p, XMLoadFloat4x4(&w))));
                }
                const std::vector<Entity> one{ scene.Wrap(id) };
                TerrainHit hit;
                if (!Raycast(scene, { x, top + 1.0f, z }, { 0.0f, -1.0f, 0.0f }, hit, 1.0e9f, Filter{ &one, filter.throughHoles })) continue;
                h = hit.point.y;
                if (ground.HoleCount() > 0)
                {
                    XMMATRIX inverse;
                    XMFLOAT3 local;
                    if (Inverse(w, inverse)) { XMStoreFloat3(&local, XMVector3Transform(XMLoadFloat3(&hit.point), inverse)); hole = ground.HoleAt(local.x, local.z); }
                }
            }
            if (found && (hole != topIsHole ? hole : h <= top)) continue;
            top = h;
            topIsHole = hole;
            found = true;
            if (which) *which = scene.Wrap(id);
        }
        if (found) height = top;
        return found;
    }

    Entity TerrainAt(Scene& scene, float x, float z)
    {
        float height = 0.0f;
        Entity terrain;
        return HeightAt(scene, x, z, height, {}, &terrain) ? terrain : Entity();
    }
}
