#include "dxpch.h"
#include "CollisionCosts.h"
#include "EditorContext.h"
#include "EditorTheme.h"
#include "physics/ColliderShapes.h"
#include "physics/ScatterSolids.h"
#include "scene/Components.h"
#include "scene/rock/LooseStones.h"
#include "scene/scatter/ScatterComponent.h"

#include "imgui.h"
#include <algorithm>
#include <unordered_map>

namespace DXEngine
{
    namespace
    {
        // 1234567 -> "1,234,567"
        std::string Number(size_t n)
        {
            std::string s = std::to_string(n);
            for (int at = static_cast<int>(s.size()) - 3; at > 0; at -= 3) s.insert(static_cast<size_t>(at), ",");
            return s;
        }

        std::string Size(size_t bytes)
        {
            char text[32];
            if (bytes < 1024 * 1024) std::snprintf(text, sizeof text, "%.0f KB", std::ceil(bytes / 1024.0));
            else std::snprintf(text, sizeof text, "%.1f MB", bytes / 1048576.0);
            return text;
        }

        const char* NameOf(const ColliderComponent& c)
        {
            return c.shape == ColliderShape::Hull ? "Hull" : c.shape == ColliderShape::Pieces ? "Pieces" : c.tolerance > 0.0f ? "Triangles" : "Exact triangles";
        }
    }

    std::vector<CollisionCosts::Row> CollisionCosts::Collect(Scene& scene)
    {
        std::vector<Row> rows;
        std::unordered_map<std::string, size_t> known;
        const auto put = [&](const std::string& name, Entity who, const ColliderShapes::Plan& plan, bool scattered)
        {
            if (plan.pieces.empty()) return;
            const auto [at, fresh] = known.try_emplace(plan.Key() + (scattered ? "s" : ""), rows.size());
            if (fresh) rows.push_back({ name, {}, scattered, plan.collider, ShapeCache::Get().CostOf(plan) });
            Row& row = rows[at->second];
            if (std::find(row.who.begin(), row.who.end(), who) == row.who.end()) row.who.push_back(who);
        };

        entt::registry& registry = scene.Registry();
        const auto solid = registry.view<ColliderComponent, TransformComponent>();
        std::vector<entt::entity> ids(solid.begin(), solid.end());
        std::sort(ids.begin(), ids.end());                       // (the first one made gives the name)
        for (const entt::entity id : ids)
        {
            const Entity e = scene.Wrap(id);
            const ColliderComponent& collider = registry.get<ColliderComponent>(id);
            const TransformComponent& t = registry.get<TransformComponent>(id);
            bool character = e.Has<TerrainComponent>();                          // (or part of one: it is its capsule and nothing else)
            for (Entity p = e; p.IsValid() && !character; p = scene.GetParent(p)) character = p.Has<CharacterControllerComponent>();
            ColliderShapes::Pose pose;
            if (character || !ColliderShapes::PoseOf(t.world, pose)) continue;
            const NameComponent* name = e.TryGet<NameComponent>();
            put(name ? name->name : "?", e, ColliderShapes::PlanFor(scene, e, collider, pose), false);
        }
        EachScatter(registry, [&](entt::entity id, const ScatterComponent& scatter, const ScatterRuntime& now)
        {
            const NameComponent* name = registry.try_get<NameComponent>(id);
            for (const ScatterItem& item : scatter.items)
                for (size_t v = 0; v < item.variants.size(); ++v)
                    if (const ScatterSolids::Shape shape = ScatterSolids::ShapeOf(item, v, now.shapes.get()); shape.solid == ScatterItem::Solid::Hull || shape.solid == ScatterItem::Solid::Exact)
                        put((name ? name->name : std::string("Scatter")) + ": " + item.name, scene.Wrap(id), shape.plan, true);
        });

        const auto cost = [](const Row& r) { return r.known ? r.known->cost : PhysicsShapes::Cost{}; };
        std::stable_sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b)
        {
            const PhysicsShapes::Cost x = cost(a), y = cost(b);
            return x.crowd != y.crowd ? x.crowd > y.crowd : x.bytes > y.bytes;
        });
        return rows;
    }

    size_t CollisionCosts::Simplify(const std::vector<Entity>& who, float tolerance)
    {
        size_t changed = 0;
        for (Entity e : who)
            if (ColliderComponent* c = e.IsValid() ? e.TryGet<ColliderComponent>() : nullptr; c && c->tolerance != tolerance) { c->tolerance = tolerance; ++changed; }
        return changed;
    }

    std::string CollisionCosts::Describe(const ShapeCache::Known& known)
    {
        if (known.none) return "not solid";
        const PhysicsShapes::Cost& c = known.cost;
        return c.pieces ? Number(c.pieces) + (c.pieces == 1 ? " wrap" : " wraps") : Number(c.triangles) + " triangles";
    }

    void CollisionCostWindow::OnImGui(EditorContext& ctx, bool& open)
    {
        if (!open) { m_Rows.clear(); m_Of = nullptr; return; }
        const float scale = EditorTheme::Scale();
        ImGui::SetNextWindowSize(ImVec2(760.0f * scale, 420.0f * scale), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(kWindowTitle, &open) && ctx.scene)
        {
            // (looked at again twice a second: a scene has hundreds)
            if (m_Of != ctx.scene || m_Looked < 0.0 || ImGui::GetTime() - m_Looked > 0.5)
            {
                m_Rows = CollisionCosts::Collect(*ctx.scene);
                m_Looked = ImGui::GetTime();
                m_Of = ctx.scene;
            }
            const EditorTheme::Palette& colours = EditorTheme::Colors();
            const ImVec4 heavyColour = colours.danger;
            size_t bytes = 0, heavy = 0, waiting = 0;
            std::vector<Entity> simplify;
            for (const CollisionCosts::Row& r : m_Rows)
            {
                if (!r.known) { ++waiting; continue; }
                bytes += r.known->cost.bytes;
                heavy += r.Heavy() ? 1 : 0;
                if (r.Heavy() && r.CanSimplify()) simplify.insert(simplify.end(), r.who.begin(), r.who.end());
            }
            ImGui::Text("%s different shapes, %s", Number(m_Rows.size()).c_str(), Size(bytes).c_str());
            if (waiting) { ImGui::SameLine(); ImGui::TextColored(colours.textDim, "(%zu being made)", waiting); }
            ImGui::SameLine();
            if (heavy) ImGui::TextColored(heavyColour, "%zu heavy", heavy);
            else if (!waiting) ImGui::TextColored(colours.textDim, "none heavy");
            if (!simplify.empty())
            {
                ImGui::SameLine();
                if (ImGui::SmallButton("Simplify the heavy ones") && CollisionCosts::Simplify(simplify)) { ctx.MarkEdited(); m_Looked = -1.0; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Their triangles may lie 1 cm from the drawn ones, instead of being exactly those.\nOne sees no difference, and there are far fewer. Ctrl+Z puts it back.");
            }

            const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
            if (ImGui::BeginTable("##costs", 6, flags))
            {
                ImGui::TableSetupScrollFreeze(0, 1);
                const char* const heads[] = { "Thing", "Shape", "Made of", "In 1 m of space", "Memory", "Made in" };
                const char* const tips[] = { "A click selects everything with this shape", nullptr, "Triangles of the shape, or its wraps, and how many triangles the model is drawn with",
                                             "The most triangles in one place, a cube of a metre. A character that walks there is tested against all of them, sixty times a second:\nfrom about 2,500 on it takes half a millisecond and more, with 10,000 several.",
                                             nullptr, "Once, when the game starts" };
                const float widths[] = { 0.25f, 0.155f, 0.255f, 0.18f, 0.08f, 0.08f };
                for (int i = 0; i < 6; ++i) ImGui::TableSetupColumn(heads[i], ImGuiTableColumnFlags_WidthStretch, widths[i]);
                ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
                for (int i = 0; i < 6; ++i)
                {
                    ImGui::TableSetColumnIndex(i);
                    ImGui::TableHeader(heads[i]);
                    if (tips[i] && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tips[i]);
                }
                bool looked = false;
                for (size_t i = 0; i < m_Rows.size(); ++i)
                {
                    const CollisionCosts::Row& r = m_Rows[i];
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    const bool selected = std::any_of(r.who.begin(), r.who.end(), [&](const Entity& e) { return ctx.selection.Is(e); });
                    const std::string name = r.name + (r.who.size() > 1 ? "  x" + std::to_string(r.who.size()) : "");
                    if (ImGui::Selectable(name.c_str(), selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
                    {
                        ctx.selection.Clear();
                        for (const Entity& e : r.who) if (e.IsValid()) ctx.selection.Add(e);
                    }
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(NameOf(r.collider));
                    ImGui::TableNextColumn();
                    if (!r.known) ImGui::TextColored(colours.textDim, "being made...");
                    else
                    {
                        ImGui::TextUnformatted(CollisionCosts::Describe(*r.known).c_str());
                        if (r.collider.tolerance > 0.0f || r.known->cost.pieces) { ImGui::SameLine(); ImGui::TextColored(colours.textDim, "of %s", Number(r.known->drawn).c_str()); }
                        ImGui::TableNextColumn();
                        if (r.known->cost.crowd == 0) ImGui::TextColored(colours.textDim, "-");
                        else if (r.Heavy())
                        {
                            ImGui::TextColored(heavyColour, "%s", Number(r.known->cost.crowd).c_str());
                            ImGui::SameLine();
                            if (!r.CanSimplify()) ImGui::TextColored(heavyColour, "heavy");
                            else if (ImGui::SmallButton("Simplify") && CollisionCosts::Simplify(r.who)) { ctx.MarkEdited(); looked = true; }
                        }
                        else ImGui::TextUnformatted(Number(r.known->cost.crowd).c_str());
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(Size(r.known->cost.bytes).c_str());
                        ImGui::TableNextColumn();
                        ImGui::Text(r.known->makeMs < 10.0f ? "%.1f ms" : "%.0f ms", r.known->makeMs);
                    }
                    ImGui::PopID();
                }
                if (looked) m_Looked = -1.0;
                ImGui::EndTable();
            }
            if (m_Rows.empty()) ImGui::TextColored(colours.textDim, "No model here is solid. Tools > Colliders makes them so.");
        }
        ImGui::End();
    }
}
