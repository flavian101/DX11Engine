#include "dxpch.h"
#include "editor/modes/ScatterSelectTool.h"
#include "editor/EditorContext.h"
#include "editor/modes/EditorMode.h"
#include "editor/PropertyGrid.h"
#include "editor/ScenePlacement.h"
#include "camera/Camera.h"
#include "scene/Components.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/Ray.h"
#include "scene/scatter/ScatterEditing.h"
#include "scene/scatter/ScatterPainting.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <map>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr size_t kMostRings = 4000;
        bool OnTerrain(const PickResult& hit) { return hit.entity.IsValid() && hit.entity.Has<TerrainComponent>(); }
    }

    std::string ScatterSelectTool::RoomNote(const ScatterSelection::Result& r)
    {
        return r.noRoom ? std::to_string(r.noRoom) + " stayed as they were: a Scatter can have " + std::to_string(ScatterComponent::kMaxEdits) + " things changed by hand." : std::string();
    }

    void ScatterSelectTool::Keep(EditorContext& ctx, Entity scatter, const ScatterSelection::Set& now)
    {
        const ScatterComponent& s = scatter.Get<ScatterComponent>();
        m_Things = ScatterSelection::Of(scatter, now);
        m_Set = ScatterSelection::SetOf(m_Things);
        m_Seen = scatter.Runtime<ScatterComponent>().placed.get();
    }

    void ScatterSelectTool::Follow(EditorContext& ctx, Entity scatter)
    {
        const Uuid self = ctx.scene->GetUuid(scatter);
        if (!(m_Of == self)) { End(ctx); Clear(); m_Of = self; m_Message.clear(); }
        if (m_Doing == Doing::Moving || m_Set.empty()) return;
        if (scatter.Runtime<ScatterComponent>().placed.get() != m_Seen) Keep(ctx, scatter, m_Set);
    }

    void ScatterSelectTool::End(EditorContext& ctx)
    {
        if (m_Doing == Doing::Moving && m_Moved) ctx.MarkEdited();
        m_Doing = Doing::Nothing;
        m_Moved = false;
        m_Seen = nullptr;                                // (looked at once more)
        m_Edits.clear();
        m_Planted.clear();
        m_Taken.clear();
    }

    size_t ScatterSelectTool::SelectAll(EditorContext& ctx, Entity scatter, std::span<const uint32_t> items)
    {
        Follow(ctx, scatter);
        Clear();
        if (items.empty()) return 0;                     // (none of them: not all of them)
        const ScatterComponent& s = scatter.Get<ScatterComponent>();
        m_Things = ScatterSelection::All(scatter, items);
        m_Set = ScatterSelection::SetOf(m_Things);
        m_Seen = scatter.Runtime<ScatterComponent>().placed.get();
        return m_Set.size();
    }

    bool ScatterSelectTool::Delete(EditorContext& ctx, Entity scatter)
    {
        if (m_Set.empty() || m_Doing != Doing::Nothing) return false;
        const ScatterSelection::Result r = ScatterSelection::Remove(scatter, m_Set);
        m_Message = RoomNote(r);
        Clear();
        if (r.changed) ctx.MarkEdited();
        return r.changed > 0;
    }

    void ScatterSelectTool::Move(EditorContext& ctx, Entity scatter, const PickResult& hit)
    {
        Scene& scene = *ctx.scene;
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        if (m_Doing == Doing::Holding)                   // now it is a move: what it starts from
        {
            const ScatterSelection::Result r = ScatterSelection::Take(scatter, m_Set);
            m_Message = RoomNote(r);
            m_Taken = r.now;
            m_Edits = s.edits;
            m_Planted = s.planted;
            m_Moved = r.changed > 0;
            m_Doing = Doing::Moving;
        }
        s.edits = m_Edits;
        s.planted = m_Planted;
        const XMFLOAT3 by{ hit.point.x - m_Grab.x, hit.point.y - m_Grab.y, hit.point.z - m_Grab.z };
        const XMVECTOR out = XMVector3Normalize(XMLoadFloat3(&hit.normal));
        const float reach = std::max(XMVectorGetX(XMVector3Length(XMLoadFloat3(&by))), 2.0f);
        const auto settle = [&](XMFLOAT3& point, Uuid& surface)
        {
            const PickResult under = ScenePlacement::Cast(scene, Ray(XMVectorSetW(XMLoadFloat3(&point) + out * reach, 1.0f), XMVectorNegate(out)), {});
            if (!under || under.distance > reach * 2.0f || !ScatterPainting::Covers(scatter, under.entity)) return false;
            point = under.point;
            surface = scene.GetUuid(under.entity);
            return true;
        };
        const ScatterSelection::Result r = ScatterSelection::Move(scatter, m_Taken, by, settle);
        m_Moved |= r.changed > 0;
        Keep(ctx, scatter, r.now);
    }

    bool ScatterSelectTool::Update(EditorContext& ctx, const ViewportInput&, Entity scatter, const Ray& mouse, const PickResult& hit, std::span<const uint32_t> items, float radius)
    {
        Scene& scene = *ctx.scene;
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        const ImGuiIO& io = ImGui::GetIO();
        Follow(ctx, scatter);
        if (m_Doing != Doing::Nothing && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) End(ctx);

        if (ctx.viewportHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && m_Doing == Doing::Nothing)
        {
            m_Message.clear();
            const auto others = [&](entt::entity o) { return scene.Registry().all_of<ScatterComponent>(o) && o != scatter.Id(); };
            ScatterEditing::Hit thing = io.KeyShift ? ScatterEditing::Hit() : ScatterEditing::Raycast(scene, mouse, hit ? hit.distance : FLT_MAX, others, true);
            if (thing && std::find(items.begin(), items.end(), thing.thing.item) != items.end())
            {
                const bool had = m_Set.contains(thing.thing);
                ScatterSelection::Set now = m_Set;
                if (io.KeyCtrl) { if (had) now.erase(thing.thing); else now.insert(thing.thing); }
                else if (!had) now = { thing.thing };
                Keep(ctx, scatter, now);
                if (!io.KeyCtrl && hit)
                {
                    m_Doing = Doing::Holding;
                    m_Grab = hit.point;
                    m_Pressed = { io.MousePos.x, io.MousePos.y };
                }
                return true;
            }
            if (!io.KeyCtrl && !io.KeyShift) Clear();
            m_Doing = io.KeyShift ? Doing::Unbrush : Doing::Brush;
        }

        if (m_Doing == Doing::Holding && std::hypot(io.MousePos.x - m_Pressed.x, io.MousePos.y - m_Pressed.y) > 3.0f && hit) Move(ctx, scatter, hit);
        else if (m_Doing == Doing::Moving && hit) Move(ctx, scatter, hit);
        else if ((m_Doing == Doing::Brush || m_Doing == Doing::Unbrush) && hit && !items.empty())
        {
            for (ScatterSelection::Where& w : ScatterSelection::Within(scatter, items, hit.point, radius, OnTerrain(hit)))
                if (m_Doing == Doing::Unbrush) m_Set.erase(w.thing);
                else if (m_Set.insert(w.thing).second) m_Things.push_back(std::move(w));
            if (m_Doing == Doing::Unbrush) std::erase_if(m_Things, [&](const ScatterSelection::Where& w) { return !m_Set.contains(w.thing); });
            m_Seen = scatter.Runtime<ScatterComponent>().placed.get();
        }
        return m_Doing != Doing::Nothing;
    }

    void ScatterSelectTool::Draw(const EditorContext& ctx, const ViewportInput& in, Entity scatter) const
    {
        if (m_Things.empty() || !ctx.camera) return;
        const ScatterComponent& s = scatter.Get<ScatterComponent>();
        const Camera& camera = *ctx.camera->GetCamera();
        const XMFLOAT4X4 view = camera.GetViewMatrix4X4(), projection = camera.GetProjection4X4();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImU32 color = IM_COL32(120, 200, 255, 240);
        size_t drawn = 0;
        for (const ScatterSelection::Where& w : m_Things)
        {
            const FoliageModel* model = nullptr;
            for (const ScatterItem& i : s.items) if (i.id == w.thing.item) model = i.ModelOf(w.variant, scatter.Runtime<ScatterComponent>().shapes.get());
            const float r = std::max(0.3f, model ? 0.5f * model->radius : 0.3f);      // (at the model's own size)
            const XMMATRIX world = XMLoadFloat4x4(&w.world);
            ImVec2 previous;
            bool have = false, any = false;
            for (int k = 0; k <= 12; ++k)
            {
                const float a = 6.2831853f * static_cast<float>(k) / 12.0f;
                XMFLOAT3 p;
                XMStoreFloat3(&p, XMVector3TransformCoord(XMVectorSet(r * std::cos(a), 0.05f, r * std::sin(a), 1.0f), world));
                XMFLOAT2 at;
                const bool ok = ViewportMath::ProjectToViewport(p, view, projection, in.imageW, in.imageH, at);
                const ImVec2 now(in.imageX + at.x, in.imageY + at.y);
                if (ok && have) { dl->AddLine(previous, now, color, 1.5f); any = true; }
                previous = now;
                have = ok;
            }
            if (any && ++drawn >= kMostRings) break;
        }
    }

    bool ScatterSelectTool::DrawPanel(EditorContext& ctx, Entity scatter, std::span<const uint32_t> items, uint32_t& replaceWith, const ScatterSelection::Again& again)
    {
        Follow(ctx, scatter);
        Scene& scene = *ctx.scene;
        ScatterComponent& s = scatter.Get<ScatterComponent>();
        ImGui::BeginDisabled(items.empty() || m_Doing != Doing::Nothing);
        if (ImGui::Button("Select all")) SelectAll(ctx, scatter, items);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Every one of the ticked items, on every surface.");
        PropertyGrid::SameLineIfFits("Select none");
        ImGui::BeginDisabled(m_Set.empty() || m_Doing != Doing::Nothing);
        if (ImGui::Button("Select none")) Clear();
        ImGui::EndDisabled();
        if (!m_Message.empty()) PropertyGrid::Note("%s", m_Message.c_str());
        if (m_Set.empty())
        {
            PropertyGrid::Note("Nothing selected. Click one of the ticked items, or drag over them.");
            return false;
        }

        std::map<uint32_t, size_t> counts;
        for (const ScatterThing& t : m_Set) ++counts[t.item];
        std::string what;
        for (const ScatterItem& i : s.items)
            if (const auto n = counts.find(i.id); n != counts.end()) what += (what.empty() ? "" : ", ") + std::to_string(n->second) + " " + (i.name.empty() ? "(no name)" : i.name);
        PropertyGrid::Note("%zu selected: %s", m_Set.size(), what.c_str());

        // each button is one undo step, and the selection follows what it made
        bool changed = false;
        const auto take = [&](const ScatterSelection::Result& r)
        {
            m_Message = RoomNote(r);
            Keep(ctx, scatter, r.now);
            if (r.changed) { ctx.MarkEdited(); changed = true; }
        };
        ImGui::BeginDisabled(m_Doing != Doing::Nothing);
        if (ImGui::Button("Turn -45")) take(ScatterSelection::Turn(scatter, m_Set, -XM_PIDIV4));
        PropertyGrid::SameLineIfFits("Turn +45");
        if (ImGui::Button("Turn +45")) take(ScatterSelection::Turn(scatter, m_Set, XM_PIDIV4));
        PropertyGrid::SameLineIfFits("Any turn");
        if (ImGui::Button("Any turn")) take(ScatterSelection::TurnAnyhow(scatter, m_Set, NextSeed()));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Each its own way round.");
        PropertyGrid::SameLineIfFits("Smaller");
        if (ImGui::Button("Smaller")) take(ScatterSelection::Resize(scatter, m_Set, 1.0f / 1.15f));
        PropertyGrid::SameLineIfFits("Bigger");
        if (ImGui::Button("Bigger")) take(ScatterSelection::Resize(scatter, m_Set, 1.15f));
        PropertyGrid::SameLineIfFits("Reapply");
        if (ImGui::Button("Reapply##selected")) take(ScatterSelection::Reapply(scatter, m_Set, again, NextSeed()));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Their item's settings again, as the Reapply tool gives them: size, turn, and gone where the rules let nothing stand.\nWhat stands as the rules put it follows them by itself.");
        PropertyGrid::SameLineIfFits("Delete");
        if (ImGui::Button("Delete")) changed |= Delete(ctx, scatter);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Takes them away. Ctrl+Z brings them back.  (Del)");
        if (s.items.size() > 1 && ItemCombo("##into", s, replaceWith))
        {
            ImGui::SameLine();
            if (ImGui::Button("Change item")) take(ScatterSelection::Replace(scatter, m_Set, replaceWith, NextSeed()));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("They become the item on the left: the same place and turn, a size of its own.");
        }
        ImGui::EndDisabled();
        return changed;
    }

    bool ScatterSelectTool::ItemCombo(const char* id, const ScatterComponent& s, uint32_t& item, float width)
    {
        const auto of = [&](uint32_t n) { return std::find_if(s.items.begin(), s.items.end(), [&](const ScatterItem& i) { return i.id == n; }); };
        if (s.items.empty()) return false;
        if (of(item) == s.items.end()) item = s.items[0].id;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * width);
        if (ImGui::BeginCombo(id, of(item)->name.c_str()))
        {
            for (const ScatterItem& i : s.items)
            {
                ImGui::PushID(static_cast<int>(i.id));
                if (ImGui::Selectable(i.name.empty() ? "(no name)" : i.name.c_str(), i.id == item)) item = i.id;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        return true;
    }
}
