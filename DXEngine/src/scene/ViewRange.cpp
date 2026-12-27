#include "dxpch.h"
#include "ViewRange.h"

namespace DXEngine
{
    namespace ViewRange
    {
        using namespace DirectX;

        bool IsBeyond(Entity e, const XMFLOAT3& eye)
        {
            const ViewRangeComponent* range = e.TryGet<ViewRangeComponent>();
            const TransformComponent* transform = e.TryGet<TransformComponent>();
            if (!range || !transform) return false;
            const XMVECTOR centre = XMVector3TransformCoord(XMLoadFloat3(&range->centre), XMLoadFloat4x4(&transform->world));
            return XMVectorGetX(XMVector3LengthSq(XMLoadFloat3(&eye) - centre)) > range->distance * range->distance;
        }

        std::vector<uint32_t> HiddenFrom(Scene& scene, const XMFLOAT3& eye)
        {
            std::vector<uint32_t> out;
            std::vector<Entity> stack;
            for (const entt::entity id : scene.Registry().view<ViewRangeComponent>())
                if (const Entity e = scene.Wrap(id); IsBeyond(e, eye)) stack.push_back(e);
            while (!stack.empty())                       // (an entity out of range below another one is listed twice: harmless, it is a set)
            {
                const Entity e = stack.back();
                stack.pop_back();
                out.push_back(static_cast<uint32_t>(e.Id()));
                for (Entity c = scene.FirstChild(e); c.IsValid(); c = scene.NextSibling(c)) stack.push_back(c);
            }
            return out;
        }
    }
}
