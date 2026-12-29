#include "dxpch.h"
#include "RowPlacement.h"
#include "EditorContext.h"
#include "EntityBounds.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    bool ArePartsOfOneThing(const std::vector<PlacedBox>& boxes)
    {
        if (boxes.size() < 2) return false;
        const auto away = [](float lo, float hi) { const float room = 0.1f * (hi - lo) + 0.01f; return lo - room > 0.0f || hi + room < 0.0f; };
        const size_t off = static_cast<size_t>(std::count_if(boxes.begin(), boxes.end(), [&](const PlacedBox& b) { return away(b.min.x, b.max.x) || away(b.min.y, b.max.y) || away(b.min.z, b.max.z); }));
        return off * 3 >= boxes.size();
    }

    RowPlacement::RowPlacement(const EditorContext& ctx)
    {
        if (!ctx.camera) return;
        const float yaw = ctx.camera->GetRotation().y, x = -std::cos(yaw), z = std::sin(yaw);            // the right of the picture (EditorCamera)
        m_AlongX = std::fabs(x) >= std::fabs(z);
        m_Way = (m_AlongX ? x : z) >= 0.0f ? 1.0f : -1.0f;
    }

    void RowPlacement::Put(Scene& scene, Entity root)
    {
        if (!root.IsValid()) return;
        TransformComponent& transform = root.Get<TransformComponent>();
        const bool first = m_All.empty();
        if (first) m_At = transform.position;
        else transform.position = m_At;
        transform.MarkDirty();
        TransformSystem::Update(scene);

        float& place = m_AlongX ? transform.position.x : transform.position.z;
        float from = place * m_Way - 0.5f, to = place * m_Way + 0.5f;                                    // (nothing to be seen: a metre)
        DirectX::XMFLOAT3 min, max;
        if (ComputeSubtreeBox(root, min, max))
        {
            const float a = (m_AlongX ? min.x : min.z) * m_Way, b = (m_AlongX ? max.x : max.z) * m_Way;
            from = std::min(a, b);
            to = std::max(a, b);
        }
        const float width = to - from;
        const float shift = first ? 0.0f : m_End + std::max(0.05f, 0.1f * std::max(width, m_Width)) - from;
        place += shift * m_Way;
        transform.MarkDirty();
        m_End = to + shift;
        m_Width = width;
        m_All.push_back(scene.GetUuid(root));
    }
}
