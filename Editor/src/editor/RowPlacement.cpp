#include "dxpch.h"
#include "RowPlacement.h"
#include "EditorContext.h"
#include "EntityBounds.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <cctype>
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

    bool AreNamedAlike(const std::string& a, const std::string& b)
    {
        const auto words = [](const std::string& name)
        {
            std::vector<std::string> all(1);
            for (const char c : name)
                if (c == '_' || c == '-' || c == ' ' || c == '.') { if (!all.back().empty()) all.emplace_back(); }
                else all.back() += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (all.back().empty()) all.pop_back();
            return all;
        };
        const std::vector<std::string> x = words(a), y = words(b);
        size_t same = 0;
        while (same < x.size() && same < y.size() && x[same] == y[same]) ++same;
        const size_t longer = std::max(x.size(), y.size());
        return same > 0 && x[0].size() >= 3 && x != y && same + 1 >= longer;
    }

    PlacedInWhole PutInItsWhole(Scene& scene, Entity root, const std::vector<Entity>& notYet)
    {
        constexpr float kBuilding = 50.0f;                       // metres across: nobody puts that down in front of them by eye
        PlacedInWhole result;
        if (!root.IsValid()) return result;
        TransformSystem::Update(scene);
        TransformComponent& mine = root.Get<TransformComponent>();
        DirectX::XMFLOAT3 min, max;
        const bool seen = ComputeSubtreeBox(root, min, max);
        if (seen)
        {
            const auto off = [](float from, float to, float at) { const float room = 0.1f * (to - from) + 0.01f; return from - at > room || to - at < -room; };
            const bool away = off(min.x, max.x, mine.position.x) || off(min.z, max.z, mine.position.z);
            if (!away && std::max(max.x - min.x, max.z - min.z) < kBuilding) return result;
        }
        else if (!scene.FirstChild(root)) return result;         // (nothing in it)

        // the model it belongs to: at the top, or in a folder there. The newest, when there are several
        const std::string& name = root.Get<NameComponent>().name;
        std::vector<Entity> models;
        for (Entity e = scene.FirstRoot(); e; e = scene.NextRoot(e))
        {
            models.push_back(e);
            if (!e.Has<MeshRendererComponent>()) for (Entity c = scene.FirstChild(e); c; c = scene.NextSibling(c)) if (scene.FirstChild(c)) models.push_back(c);
        }
        for (Entity e : models)
            if (!(e == root) && !(scene.GetParent(e) == root) && std::find(notYet.begin(), notYet.end(), e) == notYet.end() && scene.FirstChild(e) && AreNamedAlike(name, e.Get<NameComponent>().name)) result.with = e;

        TransformComponent place;
        if (result.with.IsValid()) { const TransformComponent& t = result.with.Get<TransformComponent>(); place.position = t.position; place.rotation = t.rotation; place.scale = t.scale; }
        const Entity parent = result.with.IsValid() ? scene.GetParent(result.with) : Entity();
        // A second copy of what is there already would be inside the first: that one is wanted somewhere else.
        for (Entity e : models)
        {
            if (e == root || e.Get<NameComponent>().name != name || !(scene.GetParent(e) == parent)) continue;
            const DirectX::XMFLOAT3 at = e.Get<TransformComponent>().position;
            if (at.x == place.position.x && at.y == place.position.y && at.z == place.position.z) return {};
        }
        if (parent.IsValid()) scene.SetParent(root, parent);
        TransformComponent& t = root.Get<TransformComponent>();
        t.position = place.position;
        t.rotation = place.rotation;
        t.scale = place.scale;
        t.MarkDirty();
        result.piece = true;
        return result;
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
