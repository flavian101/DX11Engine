#include "dxpch.h"
#include "editor/ColliderTools.h"
#include "editor/modes/ScatterMode.h"
#include "editor/EditorTheme.h"
#include "editor/PropertyGrid.h"
#include "editor/SceneEditing.h"
#include "editor/ScenePlacement.h"
#include "camera/Camera.h"
#include "scene/Components.h"
#include "scene/Ray.h"
#include "scene/scatter/ScatterEditing.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterPreset.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainQuery.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kPerSecond = 4.0f;               // how far a second of the brush goes at full strength (1 = all the way)
        constexpr size_t kMostDots = 1500;
        const ImGuiKey kNumbers[] = { ImGuiKey_1, ImGuiKey_2, ImGuiKey_3, ImGuiKey_4, ImGuiKey_5, ImGuiKey_6, ImGuiKey_7 };

        struct ToolInfo { const char* name; const char* tip; };
        const ToolInfo kTools[] = {
            { "Paint", "More of the ticked items under the brush, up to all their spacing and rules allow.  (1;  Shift: erase)" },
            { "Erase", "Fewer of them, down to none. What was put there by hand goes too.  (2;  Shift: paint)" },
            { "Reset", "Back to what the rules say: what was painted there fades.  (3)" },
            { "Place one", "A click puts one exactly there, whatever the rules say. Shift + click takes the one under the mouse away.  (4)" },
            { "Select", "Many at once: click one, or drag over them (Ctrl: more, Shift: fewer). Drag a selected one to move them all.  (5)" },
            { "Reapply", "What was planted or changed by hand takes its item's settings again: a new size and turn, and gone where the rules let nothing stand.  (6)" },
            { "Replace", "The ticked items under the brush become another item.  (7)" } };

        Entity SelectedScatter(const EditorContext& ctx)
        {
            const Entity e = ctx.selection.Get();
            return e.IsValid() && e.Has<ScatterComponent>() ? e : Entity();
        }

        bool Toggle(const char* label, bool on)
        {
            if (on) ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::Colors().accent);
            const bool pressed = ImGui::Button(label);
            if (on) ImGui::PopStyleColor();
            return pressed;
        }

        bool Paints(ScatterMode::Tool t) { return t == ScatterMode::Tool::Paint || t == ScatterMode::Tool::Erase || t == ScatterMode::Tool::Reset; }
        bool OnTerrain(const PickResult& hit) { return hit.entity.IsValid() && hit.entity.Has<TerrainComponent>(); }
    }

    std::vector<uint32_t> ScatterMode::Ticked(const ScatterComponent& s) const
    {
        std::vector<uint32_t> ids;
        for (const ScatterItem& i : s.items)
            if (i.enabled && std::find(m_Unticked.begin(), m_Unticked.end(), i.id) == m_Unticked.end()) ids.push_back(i.id);
        return ids;
    }

    void ScatterMode::Tick(uint32_t item, bool on)
    {
        std::erase(m_Unticked, item);
        if (!on) m_Unticked.push_back(item);
    }

    void ScatterMode::TickOnly(Uuid scatter, const ScatterComponent& s, uint32_t item)
    {
        m_TicksOf = scatter;
        m_Unticked.clear();
        for (const ScatterItem& i : s.items) if (i.id != item) m_Unticked.push_back(i.id);
    }

    void ScatterMode::OnEnter(EditorContext& ctx)
    {
        ctx.hand.Clear();                                // the mode is about the whole Scatter
        if (!ctx.scene || SelectedScatter(ctx).IsValid()) return;
        // the only Scatter there is, or the one over what is selected
        std::vector<Entity> all, over;
        const Entity selected = ctx.selection.Get();
        for (auto [id, s] : ctx.scene->Registry().view<ScatterComponent>().each())
        {
            all.push_back(ctx.scene->Wrap(id));
            if (selected.IsValid() && std::find(s.surfaces.begin(), s.surfaces.end(), ctx.scene->GetUuid(selected)) != s.surfaces.end()) over.push_back(all.back());
        }
        if (over.size() == 1 || (!selected.IsValid() && all.size() == 1))
        {
            ctx.selection.Set(over.size() == 1 ? over[0] : all[0]);
            ctx.revealSelection = true;
        }
    }

    bool ScatterMode::ShowsGizmo(const EditorContext& ctx) const { return !SelectedScatter(ctx).IsValid(); }

    void ScatterMode::EndStroke(EditorContext& ctx)
    {
        if (m_Changed) ctx.MarkEdited();                 // one undo step for the whole stroke
        m_Stroking = m_Changed = m_HasLast = false;
    }

    void ScatterMode::Choose(EditorContext& ctx, Tool now)
    {
        EndStroke(ctx);
        m_Select.End(ctx);
        m_Message.clear();
        tool = now;
    }

    bool ScatterMode::Again(EditorContext& ctx, Entity e, const PickResult* at, uint32_t seed)
    {
        ScatterComponent& s = e.Get<ScatterComponent>();
        std::vector<uint32_t> items = Ticked(s);
        if (tool == Tool::Replace) std::erase(items, replaceWith);
        if (items.empty()) return false;                 // (an empty list would mean every item)
        const ScatterSelection::Set which = ScatterSelection::SetOf(at ? ScatterSelection::Within(*ctx.scene, s, items, at->point, radius, OnTerrain(*at))
                                                                       : ScatterSelection::All(*ctx.scene, s, items));
        const ScatterSelection::Result r = tool == Tool::Replace ? ScatterSelection::Replace(*ctx.scene, s, which, replaceWith, seed)
                                                                 : ScatterSelection::Reapply(*ctx.scene, s, which, again, seed);
        m_Message = ScatterSelectTool::RoomNote(r);
        return r.changed > 0;
    }

    // ---------------------------------------------------------------- the viewport
    bool ScatterMode::OnViewport(EditorContext& ctx, const ViewportInput& in)
    {
        Entity e = SelectedScatter(ctx);
        if (!e.IsValid() || ctx.flying || !ctx.camera || !ctx.scene)
        {
            EndStroke(ctx);
            m_Select.End(ctx);
            if (!ctx.flying && !e.IsValid()) in.Hint(ImGui::GetWindowDrawList(), "Scatter: choose one in the Tools window, or make one over what is selected   |   Esc: Select");
            return false;
        }
        Scene& scene = *ctx.scene;
        ScatterComponent& s = e.Get<ScatterComponent>();
        const Uuid self = scene.GetUuid(e);
        if (!(m_TicksOf == self)) { m_TicksOf = self; m_Unticked.clear(); }
        const ImGuiIO& io = ImGui::GetIO();
        const bool over = ctx.viewportHovered, down = ImGui::IsMouseDown(ImGuiMouseButton_Left), clicked = over && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        if (m_Stroking && (!down || !(m_StrokeOn == self))) EndStroke(ctx);
        if (over && io.KeyCtrl && io.MouseWheel != 0.0f) radius = std::clamp(radius * std::pow(1.1f, io.MouseWheel), kLeast, kMost);

        PickResult hit;
        XMFLOAT3 origin, direction;
        const bool ray = (over || m_Stroking) && in.MouseRay(ctx, origin, direction);
        const Ray mouse = ray ? Ray(XMVectorSet(origin.x, origin.y, origin.z, 1.0f), XMVector3Normalize(XMLoadFloat3(&direction))) : Ray(XMVectorSet(0, 0, 0, 1), XMVectorSet(0, 0, 1, 0));
        if (ray) hit = ScenePlacement::Cast(scene, mouse, {});
        const bool covered = hit && ScatterPainting::Covers(scene, s, hit.entity);
        // Shift: the other way
        const Tool now = io.KeyShift && tool == Tool::Paint ? Tool::Erase : io.KeyShift && tool == Tool::Erase ? Tool::Paint : tool;
        const std::vector<uint32_t> ticked = Ticked(s);

        if (tool != Tool::Select) m_Select.End(ctx);
        if (tool == Tool::Select) m_Stroking = m_Select.Update(ctx, in, e, mouse, hit, ticked, radius);
        else if (io.KeyCtrl)
        {
            if (clicked && !m_Stroking && hit && !covered && ScatterSystem::HasSurface(scene, hit.entity))
            {
                s.surfaces.push_back(scene.GetUuid(hit.entity));
                ctx.MarkEdited();
            }
        }
        else if (tool == Tool::One)
        {
            if (clicked && io.KeyShift)
            {
                // (the thing itself under the mouse, nothing nearer in front of it)
                const auto others = [&](entt::entity o) { return scene.Registry().all_of<ScatterComponent>(o) && o != e.Id(); };
                if (const ScatterEditing::Hit thing = ScatterEditing::Raycast(scene, mouse, hit ? hit.distance : FLT_MAX, others, true);
                    thing && std::find(ticked.begin(), ticked.end(), thing.thing.item) != ticked.end())
                {
                    ScatterThing gone = thing.thing;
                    if (ScatterEditing::Remove(scene, s, gone)) ctx.MarkEdited();
                }
            }
            else if (clicked && covered && !ticked.empty())
            {
                // of several ticked items, one after the other as chance has it
                const uint32_t item = ticked[static_cast<size_t>(ScatterGenerator::Unit(ScatterGenerator::MixIds(s.seed, s.nextEdit), 9) * static_cast<float>(ticked.size())) % ticked.size()];
                ScatterThing thing;
                if (ScatterEditing::Add(scene, s, item, scene.GetUuid(hit.entity), hit.point, hit.normal, thing)) ctx.MarkEdited();
            }
        }
        else
        {
            if (clicked && covered && !ticked.empty()) { m_Stroking = true; m_Changed = m_HasLast = false; m_StrokeOn = self; m_StrokeSeed = m_Select.NextSeed(); }
            if (m_Stroking && covered && (tool == Tool::Reapply || tool == Tool::Replace)) m_Changed |= Again(ctx, e, &hit, m_StrokeSeed);
            else if (m_Stroking && covered)
            {
                ScatterPainting::Dab dab;
                dab.tool = now == Tool::Paint ? ScatterPainting::Tool::Paint : now == Tool::Erase ? ScatterPainting::Tool::Erase : ScatterPainting::Tool::Clear;
                dab.onTerrain = OnTerrain(hit);
                dab.radius = radius;
                dab.hardness = hardness;
                dab.amount = std::min(strength * kPerSecond * std::min(io.DeltaTime, 0.1f), 1.0f);
                // a quick flick leaves no gaps: dabs along the way from the last one
                const XMVECTOR to = XMLoadFloat3(&hit.point), from = m_HasLast ? XMLoadFloat3(&m_Last) : to;
                const int steps = std::clamp(static_cast<int>(std::ceil(XMVectorGetX(XMVector3Length(to - from)) / (radius * 0.4f))), 1, 32);
                for (int i = 1; i <= steps; ++i)
                {
                    XMStoreFloat3(&dab.point, XMVectorLerp(from, to, static_cast<float>(i) / static_cast<float>(steps)));
                    m_Changed |= ScatterPainting::Apply(scene, s, ticked, dab);
                }
                m_Last = hit.point;
                m_HasLast = true;
            }
            else m_HasLast = false;                      // (off the surfaces: it goes on where it comes back)
        }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(ImVec2(in.imageX, in.imageY), ImVec2(in.imageX + in.imageW, in.imageY + in.imageH), true);
        if (hit) DrawBrush(ctx, in, s, hit, covered, now);
        if (tool == Tool::Select) m_Select.Draw(ctx, in, e);
        dl->PopClipRect();
        if (s.items.empty()) in.Hint(dl, "Scatter: it has no items yet, add one in the Inspector");
        else if (ticked.empty()) in.Hint(dl, "Scatter: tick an item in the Tools window to paint it");
        else if (tool == Tool::Select)
            in.Hint(dl, ("Scatter: click or drag to select   |   Ctrl: more   |   Shift: fewer   |   drag a selected one: move   |   Del: remove (" + std::to_string(m_Select.Selection().size()) + ")   |   Esc: Select mode").c_str());
        else if (hit && !covered && ScatterSystem::HasSurface(scene, hit.entity))
            in.Hint(dl, ("'" + hit.entity.Get<NameComponent>().name + "' is not one of its surfaces: Ctrl+click adds it   |   Esc: Select").c_str());
        else if (tool == Tool::One) in.Hint(dl, "Scatter: click puts one there   |   Shift+click: take one away   |   1 .. 7: tools   |   Esc: Select");
        else if (tool == Tool::Reapply || tool == Tool::Replace) in.Hint(dl, tool == Tool::Reapply ? "Scatter: drag over them to give them their item's settings again   |   [ ]  Ctrl+wheel: size   |   Esc: Select"
                                                                                                    : "Scatter: drag over them to change them into the other item   |   [ ]  Ctrl+wheel: size   |   Esc: Select");
        else in.Hint(dl, "Scatter: drag to paint   |   Shift: the other way   |   [ ]  Ctrl+wheel: size   |   1 .. 7: tools   |   Esc: Select");
        return over || m_Stroking;
    }

    void ScatterMode::DrawBrush(EditorContext& ctx, const ViewportInput& in, const ScatterComponent& s, const PickResult& hit, bool covered, Tool now) const
    {
        Scene& scene = *ctx.scene;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        Camera& camera = *ctx.camera->GetCamera();
        const XMFLOAT4X4 view = camera.GetViewMatrix4X4(), projection = camera.GetProjection4X4();
        const auto toScreen = [&](const XMFLOAT3& p, ImVec2& out)
        {
            XMFLOAT2 at;
            if (!ViewportMath::ProjectToViewport(p, view, projection, in.imageW, in.imageH, at)) return false;
            out = ImVec2(in.imageX + at.x, in.imageY + at.y);
            return true;
        };
        const ImU32 color = !covered ? IM_COL32(150, 150, 150, 200) : now == Tool::Erase ? IM_COL32(255, 110, 90, 235) : now == Tool::Reset ? IM_COL32(235, 235, 235, 235) : now == Tool::Select ? IM_COL32(120, 200, 255, 235) : now == Tool::Reapply || now == Tool::Replace ? IM_COL32(255, 210, 120, 235) : IM_COL32(120, 230, 120, 235);
        ImVec2 middle;
        if (toScreen(hit.point, middle)) dl->AddCircleFilled(middle, 3.0f, color);
        if (tool == Tool::One) return;

        // the ring: on a terrain it hugs the ground, elsewhere it lies flat on the side that was met
        const bool terrain = OnTerrain(hit);
        const XMVECTOR normal = terrain ? XMVectorSet(0, 1, 0, 0) : XMVector3Normalize(XMLoadFloat3(&hit.normal));
        const XMVECTOR side = XMVector3Normalize(XMVector3Cross(normal, std::fabs(XMVectorGetY(normal)) < 0.9f ? XMVectorSet(0, 1, 0, 0) : XMVectorSet(1, 0, 0, 0)));
        const XMVECTOR other = XMVector3Cross(normal, side);
        for (const float r : { radius, radius * hardness })
        {
            if (r < radius * 0.02f || (r != radius && !Paints(now))) continue;
            ImVec2 previous;
            bool have = false;
            for (int i = 0; i <= 64; ++i)
            {
                const float a = 6.2831853f * static_cast<float>(i) / 64.0f;
                XMFLOAT3 p;
                XMStoreFloat3(&p, XMLoadFloat3(&hit.point) + side * (r * std::cos(a)) + other * (r * std::sin(a)) + normal * (radius * 0.01f));
                if (terrain) { float y = p.y; if (TerrainQuery::HeightAt(scene, p.x, p.z, y)) p.y = y + 0.05f; }
                ImVec2 at;
                const bool ok = toScreen(p, at);
                if (ok && have) dl->AddLine(previous, at, r == radius ? color : (color & 0x00FFFFFF) | 0x70000000, r == radius ? 2.0f : 1.0f);
                previous = at;
                have = ok;
            }
        }

        // the places round it
        if (!showPlaces || !Paints(now) || !s.runtime.placed) return;
        const float reach = radius * 1.4f;
        const std::vector<uint32_t> ticked = Ticked(s);
        const XMFLOAT3 eye = camera.GetPositionFloat3();
        size_t dots = 0;
        for (const ScatterPatch& patch : s.runtime.placed->patches)
        {
            if (!patch.spots || std::find(ticked.begin(), ticked.end(), patch.item) == ticked.end()) continue;
            Entity surface = scene.FindByUuid(patch.surface);
            if (!surface || !ScatterSystem::IsSurface(surface)) continue;
            const TerrainComponent* t = surface.TryGet<TerrainComponent>();
            const Heightfield* ground = t ? t->heightfield.get() : nullptr;
            XMFLOAT4X4 rigid;
            XMFLOAT3X3 stretch;
            ScatterGenerator::Split(surface.Get<TransformComponent>().world, rigid, stretch);
            const XMMATRIX toWorld = XMLoadFloat4x4(&rigid), toOwn = XMMatrixInverse(nullptr, XMLoadFloat3x3(&stretch));
            XMFLOAT3 c;                                  // the brush, in the space of the spots
            XMStoreFloat3(&c, XMVector3TransformCoord(XMLoadFloat3(&hit.point), XMMatrixInverse(nullptr, toWorld)));
            const ScatterMask* mask = nullptr;
            for (const ScatterMask& m : s.masks) if (m.item == patch.item && m.surface == patch.surface) mask = &m;
            const auto outside = [&](int32_t key, float v) { return v + reach < static_cast<float>(key) * ScatterGenerator::kTile || v - reach > static_cast<float>(key + 1) * ScatterGenerator::kTile; };
            for (const ScatterSpots::Tile& tile : patch.spots->tiles)
            {
                if (outside(tile.key[0], c.x) || outside(tile.key[2], c.z) || (!ground && outside(tile.key[1], c.y))) continue;
                for (const ScatterSpots::Spot& spot : tile.spots)
                {
                    XMFLOAT3 at = spot.at, own;
                    XMStoreFloat3(&own, XMVector3TransformNormal(XMLoadFloat3(&at), toOwn));
                    if (std::hypot(at.x - c.x, ground && terrain ? 0.0f : at.y - c.y, at.z - c.z) > reach && !ground) continue;
                    if (ground)
                    {
                        at.y = ground->HeightAt(own.x, own.z) * stretch._22;
                        if (std::hypot(at.x - c.x, terrain ? 0.0f : at.y - c.y, at.z - c.z) > reach) continue;
                    }
                    XMFLOAT3 world, facing;
                    XMStoreFloat3(&world, XMVector3TransformCoord(XMLoadFloat3(&at), toWorld));
                    XMStoreFloat3(&facing, XMVector3TransformNormal(XMLoadFloat3(&spot.normal), toWorld));
                    // (not the ones on the far side of a rock)
                    if (!ground && facing.x * (eye.x - world.x) + facing.y * (eye.y - world.y) + facing.z * (eye.z - world.z) < 0.0f) continue;
                    ImVec2 dot;
                    if (!toScreen(world, dot)) continue;
                    const float painted = mask ? mask->At(own) : 0.0f;
                    const int alpha = 70 + static_cast<int>(std::min(std::fabs(painted), 1.0f) * 170.0f);
                    dl->AddCircleFilled(dot, painted == 0.0f ? 1.5f : 2.5f, painted > 0.0f ? IM_COL32(110, 240, 110, alpha) : painted < 0.0f ? IM_COL32(255, 90, 70, alpha) : IM_COL32(220, 220, 220, alpha), 6);
                    if (++dots >= kMostDots) return;
                }
            }
        }
    }

    bool ScatterMode::HandleKeys(EditorContext& ctx)
    {
        Entity e = SelectedScatter(ctx);
        if (!e.IsValid()) return false;
        if (tool == Tool::Select && ctx.scene && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) m_Select.Delete(ctx, e);
        const ImGuiIO& io = ImGui::GetIO();
        if (!io.KeyShift && !io.KeyCtrl)
            for (size_t i = 0; i < std::size(kNumbers); ++i)
                if (ImGui::IsKeyPressed(kNumbers[i], false)) Choose(ctx, static_cast<Tool>(i));
        if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket, true))  radius = std::max(radius * 0.9f, kLeast);
        if (ImGui::IsKeyPressed(ImGuiKey_RightBracket, true)) radius = std::min(radius * 1.1f, kMost);
        return true;                                     // Delete: with a brush in the hand it does not take the whole Scatter away
    }

    // ---------------------------------------------------------------- the panel
    bool ScatterMode::ChoosePanel(EditorContext& ctx)
    {
        PropertyGrid::Note("A Scatter places many things by rules on the objects it covers. Here you paint where there are more or fewer of them.");
        if (!ctx.scene) return false;
        size_t n = 0;
        for (auto [id, s] : ctx.scene->Registry().view<ScatterComponent>().each())
        {
            Entity e = ctx.scene->Wrap(id);
            if (n++ == 0) ImGui::SeparatorText("In this scene");
            ImGui::PushID(static_cast<int>(static_cast<uint32_t>(id)));
            const bool chosen = ImGui::Selectable(e.Get<NameComponent>().name.c_str());
            ImGui::PopID();
            if (chosen) { ctx.selection.Set(e); ctx.revealSelection = true; }
        }
        ImGui::Spacing();
        bool make = ImGui::Button("New Scatter", ImVec2(-FLT_MIN, 0));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Over the selected objects, or over the first terrain when none of them has a surface.");
        ScatterComponent preset;
        if (ImGui::Button("New Scatter from a preset...", ImVec2(-FLT_MIN, 0))) ImGui::OpenPopup("preset");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("With the items of a preset: a Scatter's Presets button in the Inspector saves one.");
        if (ImGui::BeginPopup("preset"))
        {
            make |= m_Presets.Menu(ctx, preset, false);
            ImGui::EndPopup();
        }
        if (!m_Presets.Message().empty()) PropertyGrid::Note("%s", m_Presets.Message().c_str());
        if (!make) return false;
        Entity e = SceneEditing::CreateScatter(*ctx.scene, ctx.selection.All());
        if (preset.items.empty()) ColliderTools::Placed(ctx, e);         // (a preset says itself what is solid)
        if (!preset.items.empty()) ScatterPreset::Use(e.Get<ScatterComponent>(), preset.items, true);
        ctx.selection.Set(e);
        ctx.revealSelection = true;
        ctx.MarkEdited();
        return true;
    }

    bool ScatterMode::DrawPanel(EditorContext& ctx)
    {
        Entity e = SelectedScatter(ctx);
        if (!e.IsValid() || !ctx.scene) return ChoosePanel(ctx);
        ScatterComponent& s = e.Get<ScatterComponent>();
        const Uuid self = ctx.scene->GetUuid(e);
        if (!(m_TicksOf == self)) { m_TicksOf = self; m_Unticked.clear(); }

        for (size_t i = 0; i < static_cast<size_t>(Tool::Count); ++i)
        {
            if (i) PropertyGrid::SameLineIfFits(kTools[i].name);
            if (Toggle(kTools[i].name, tool == static_cast<Tool>(i))) Choose(ctx, static_cast<Tool>(i));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kTools[i].tip);
        }
        if (tool != Tool::One && PropertyGrid::Section("Brush") && PropertyGrid::Begin("brush"))
        {
            PropertyGrid::Float("Size", radius, radius * 0.01f, kLeast, kMost, "%.2f m", "The brush radius.  [ ]  or  Ctrl + mouse wheel  in the viewport.");
            if (Paints(tool))
            {
                PropertyGrid::Slider("Strength", strength, 0.01f, 1.0f, "%.2f");
                PropertyGrid::Slider("Falloff", hardness, 0.0f, 1.0f, "%.2f");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("How much of the brush is full strength: 0 a soft dome, 1 a flat disc.");
                PropertyGrid::Checkbox("Show places", showPlaces, "The places the spacing leaves, round the brush: green where more was painted, red where less.");
            }
            PropertyGrid::End();
        }

        bool changed = false;
        ImGui::SeparatorText(tool == Tool::One ? "Place" : Paints(tool) ? "Paint" : "Items");
        if (s.items.empty()) PropertyGrid::Note("It has no items yet: add one in the Inspector.");
        for (const ScatterItem& item : s.items)
        {
            ImGui::PushID(static_cast<int>(item.id));
            ImGui::BeginDisabled(!item.enabled);
            bool on = item.enabled && std::find(m_Unticked.begin(), m_Unticked.end(), item.id) == m_Unticked.end();
            char label[160];
            std::snprintf(label, sizeof label, "%s###tick", item.name.empty() ? "(no name)" : item.name.c_str());
            if (ImGui::Checkbox(label, &on)) Tick(item.id, on);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip(item.enabled ? "The brush is for the ticked ones. Its settings are in the Inspector." : "It is switched off in the Inspector.");
            if (ScatterPainting::Painted(s, item.id))
            {
                const float width = ImGui::CalcTextSize("Clear").x + ImGui::GetStyle().FramePadding.x * 2.0f;
                ImGui::SameLine(std::max(ImGui::GetContentRegionMax().x - width, 0.0f));
                if (ImGui::SmallButton("Clear")) { changed = ScatterPainting::ClearAll(s, item.id); ctx.MarkEdited(); }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Takes off everything painted for it, on every surface.");
            }
            ImGui::PopID();
        }
        const std::vector<uint32_t> ticked = Ticked(s);
        if (tool == Tool::Select)
        {
            ImGui::SeparatorText("Selected");
            changed |= m_Select.DrawPanel(ctx, e, ticked, replaceWith, again);
        }
        if (tool == Tool::Reapply || tool == Tool::Replace)
        {
            const bool replaces = tool == Tool::Replace;
            ImGui::SeparatorText(kTools[static_cast<size_t>(tool)].name);
            if (replaces && PropertyGrid::Begin("replace"))
            {
                PropertyGrid::Label("They become", "What the ticked items turn into. Place and turn stay, the size is the new item's.");
                ScatterSelectTool::ItemCombo("##with", s, replaceWith, 1.0f);
                PropertyGrid::End();
            }
            else if (!replaces && PropertyGrid::Begin("reapply"))
            {
                PropertyGrid::Checkbox("New size", again.size, "Between the item's Smallest and Biggest.");
                PropertyGrid::Checkbox("New turn", again.turn, "About the upright, as far as the item's Random turn says.");
                PropertyGrid::Checkbox("Where it stands", again.ground, "Take away those that stand where the item's rules let nothing stand.");
                PropertyGrid::End();
            }
            ImGui::BeginDisabled(ticked.empty() || m_Stroking);
            if (ImGui::Button(replaces ? "Replace everywhere" : "Reapply everywhere", ImVec2(-FLT_MIN, 0)) && Again(ctx, e, nullptr, m_Select.NextSeed())) { ctx.MarkEdited(); changed = true; }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Every one of the ticked items at once. Ctrl+Z takes it back.");
            if (!replaces) PropertyGrid::Note("For things that were planted or changed by hand. What stands as the rules put it follows them by itself.");
        }
        if (!m_Message.empty()) PropertyGrid::Note("%s", m_Message.c_str());
        if (Paints(tool) && !s.items.empty())
        {
            ImGui::BeginDisabled(ticked.empty() || m_Stroking);
            if (ImGui::Button("Fill") && ScatterSelection::Fill(s, ticked)) { ctx.MarkEdited(); changed = true; }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("The ticked items everywhere, as many as their spacing and rules allow: density 1, and what was painted for them is forgotten.");
            PropertyGrid::SameLineIfFits("Remove all");
            if (ImGui::Button("Remove all") && ScatterSelection::Clear(s, ticked)) { ctx.MarkEdited(); changed = true; }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Every one of the ticked items goes, planted and placed by hand too: density 0. The brush puts new ones. Ctrl+Z brings them back.");
            ImGui::EndDisabled();
        }
        for (const ScatterItem& item : s.items)
            if (item.enabled && item.density >= 1.0f && tool == Tool::Paint && !ScatterPainting::Painted(s, item.id) && std::find(m_Unticked.begin(), m_Unticked.end(), item.id) == m_Unticked.end())
            {
                PropertyGrid::Note("'%s' already stands wherever its spacing and rules allow. For only where you paint, set its density to 0.", item.name.c_str());
                if (ImGui::Button("Only where painted"))
                {
                    for (ScatterItem& i : s.items) if (i.id == item.id) i.density = 0.0f;
                    ctx.MarkEdited();
                    changed = true;
                }
                break;
            }
        return changed;
    }
}
