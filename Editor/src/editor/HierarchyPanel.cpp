#include "dxpch.h"
#include "HierarchyPanel.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "SceneEditing.h"
#include "physics/TriggerComponent.h"
#include "scene/SceneDoorComponent.h"
#include "ui/ScreenComponents.h"
#include "audio/SoundComponents.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/EditorFlags.h"
#include "scene/LinkedCopies.h"
#include "scene/prefab/Prefab.h"

#include "imgui.h"
#include "imgui_internal.h"      // RenderTextClipped

namespace DXEngine
{
    namespace
    {
        const char* kPayload = "DX_ENTITY";

        EditorIcons::Kind KindOf(Entity e)
        {
            const EditorTheme::Palette& p = EditorTheme::Colors();
            if (Prefabs::IsCopy(e)) return { Icon::Prefab, e.Get<PrefabComponent>().missing.empty() ? p.accent : p.danger };
            if (const LightComponent* l = e.TryGet<LightComponent>())
                return { l->type == LightType::Directional ? Icon::Sun : l->type == LightType::Spot ? Icon::Spot : Icon::Light, p.kindLight };
            if (e.Has<ParticleEmitterComponent>()) return { Icon::Particles, p.kindParticles };
            if (e.Has<CameraComponent>())       return { Icon::Camera, p.kindSky };
            if (e.Has<SkyboxComponent>())       return { Icon::Sky, p.kindSky };
            if (IsCollisionShape(e))            return { Icon::Wireframe, p.kindTrigger };      // (solid, not drawn)
            if (e.Has<MeshRendererComponent>()) return { Icon::Mesh, p.kindMesh };
            if (e.Has<ScatterComponent>())      return { Icon::Grid, p.kindTexture };
            if (e.Has<ReflectionProbeComponent>()) return { Icon::Probe, p.kindProbe };
            if (e.Has<ScreenRectComponent>())
                return { e.Has<ScreenTextComponent>() && !e.Has<ScreenButtonComponent>() ? Icon::Letters : e.Has<ScreenImageComponent>() && !e.Has<ScreenMenuComponent>() ? Icon::Image : Icon::Screen, p.kindScreen };
            if ((e.Has<SoundComponent>() || e.Has<SoundSpaceComponent>()) && !e.Has<MeshRendererComponent>()) return { Icon::Sound, p.kindSound };
            if (e.Has<SceneDoorComponent>())    return { Icon::Door, p.kindTrigger };
            if (e.Has<TriggerComponent>())      return { Icon::Trigger, p.kindTrigger };
            if (e.Has<PathComponent>())         return { Icon::Path, p.kindPath };
            // nothing itself: an object in parts looks like an object, anything else with things in it like a folder
            Scene* scene = e.GetScene();
            const Entity first = scene ? scene->FirstChild(e) : Entity();
            if (!first.IsValid() || e.Has<CharacterControllerComponent>()) return { Icon::Entity, p.kindEmpty };
            int parts = 0;
            for (Entity c = first; c.IsValid() && parts >= 0; c = scene->NextSibling(c))
            {
                const MeshRendererComponent* mesh = c.TryGet<MeshRendererComponent>();
                parts = mesh && mesh->visible && !scene->FirstChild(c).IsValid() && parts < 12 ? parts + 1 : -1;
            }
            return parts > 0 ? EditorIcons::Kind{ Icon::Mesh, p.kindMesh } : EditorIcons::Kind{ Icon::Folder, p.kindFolder };
        }

        // What a drag of 'dragged' carries: the whole selection when that row is part of it, otherwise only the row.
        std::vector<Entity> Carried(EditorContext& ctx, Entity dragged)
        {
            return ctx.selection.Is(dragged) ? ctx.selection.All() : std::vector<Entity>{ dragged };
        }

        Entity FromPayload(Scene& scene, const ImGuiPayload* payload)
        {
            if (!payload || payload->DataSize != sizeof(uint32_t)) return Entity();
            const entt::entity id = static_cast<entt::entity>(*static_cast<const uint32_t*>(payload->Data));
            return scene.Registry().valid(id) ? scene.Wrap(id) : Entity();
        }

        // Where a drop on a row goes: its top quarter puts the dragged before it, its bottom quarter after it, the middle under it.
        enum class Drop { Before, Into, After };

        // The entities a hierarchy command acts on: the whole selection when 'e' is part of it, otherwise 'e' alone.
        std::vector<Entity> Chosen(EditorContext& ctx, Entity e)
        {
            return ctx.selection.Is(e) ? ctx.selection.All() : std::vector<Entity>{ e };
        }

        void Descendants(Scene& scene, Entity e, std::vector<Entity>& out)
        {
            for (Entity c = scene.FirstChild(e); c.IsValid(); c = scene.NextSibling(c))
            {
                out.push_back(c);
                Descendants(scene, c, out);
            }
        }
    }

    void HierarchyPanel::SelectByClick(EditorContext& ctx, Entity clicked)
    {
        ctx.hand.Clear();                                    // a row is the whole Scatter, not the one thing of it that was chosen
        const ImGuiIO& io = ImGui::GetIO();
        if (io.KeyShift && m_Anchor.IsValid())
        {
            // a range of the rows as they are listed now (collapsed children are not in it), from the anchor to the click
            const std::vector<HierarchyRow>& rows = m_Model.Rows();
            size_t from = rows.size(), to = rows.size();
            for (size_t i = 0; i < rows.size(); ++i)
            {
                if (rows[i].entity == m_Anchor) from = i;
                if (rows[i].entity == clicked) to = i;
            }
            if (from < rows.size() && to < rows.size())
            {
                std::vector<Entity> picked = io.KeyCtrl ? ctx.selection.All() : std::vector<Entity>{};
                if (from <= to) for (size_t i = from; i <= to; ++i) picked.push_back(rows[i].entity);
                else            for (size_t i = from + 1; i-- > to;) picked.push_back(rows[i].entity);       // the clicked row ends up last: the primary
                ctx.selection.SetMany(picked);
                return;                                                  // the anchor stays: the next Shift+click starts from the same place
            }
        }
        if (io.KeyCtrl)
            ctx.selection.Toggle(clicked);
        else
            ctx.selection.Set(clicked);
        m_Anchor = clicked;
    }

    void HierarchyPanel::BeginRename(Entity e)
    {
        if (!e.IsValid()) return;
        m_RenameEntity = e;
        snprintf(m_RenameBuffer, sizeof(m_RenameBuffer), "%s", e.Get<NameComponent>().name.c_str());
        m_RenameFocus = true;
    }

    void HierarchyPanel::OnImGui(EditorContext& ctx, bool* open)
    {
        if (open && !*open) return;
        if (!ImGui::Begin(kWindowTitle, open))
        {
            ImGui::End();
            return;
        }
        if (!ctx.scene)
        {
            ImGui::TextDisabled("No scene");
            ImGui::End();
            return;
        }
        Scene& scene = *ctx.scene;
        const EditorTheme::Palette& pal = EditorTheme::Colors();

        // ---- top bar: search (with a clear button) and add ----
        const float button = ImGui::GetFrameHeight();
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        {
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - (button + spacing) * 3.0f);
            ImGui::SetNextItemAllowOverlap();                // the clear button sits inside the field and must get the click
            ImGui::InputTextWithHint("##filter", "Search...  (t:light)", m_Filter, sizeof(m_Filter));
            const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            if (m_Filter[0])      // a clear button inside the field's right edge
            {
                ImGui::SetCursorScreenPos(ImVec2(max.x - button, min.y));
                if (EditorIcons::Button("##clearfilter", Icon::Close, false, "Clear", button))
                    m_Filter[0] = '\0';
                ImGui::SetCursorScreenPos(ImVec2(max.x + spacing, min.y));
            }
            else
            {
                EditorIcons::Draw(ImGui::GetWindowDrawList(), Icon::Search, ImVec2(max.x - button * 0.5f, (min.y + max.y) * 0.5f), button * 0.5f,
                                  ImGui::ColorConvertFloat4ToU32(pal.textDim));
                ImGui::SameLine();
            }
            if (EditorIcons::Button("##collapse", Icon::List, false, "Close every folder", button))
                m_Model.SetSubtreeExpanded(scene, Entity(), false);
            ImGui::SameLine();
            const bool typed = !HierarchyFilter::Parse(m_Filter).types.empty();
            if (EditorIcons::Button("##types", Icon::Filter, typed, "Show one kind: meshes, lights, cameras, ...", button))
                ImGui::OpenPopup("##typemenu");
            if (ImGui::BeginPopup("##typemenu"))
            {
                DrawFilterMenu();
                ImGui::EndPopup();
            }
            ImGui::SameLine();
            if (EditorIcons::Button("##add", Icon::Plus, false, "Create", button))
                ImGui::OpenPopup("##create");
            if (ImGui::BeginPopup("##create"))
            {
                DrawCreateMenu(ctx, Entity());
                ImGui::EndPopup();
            }
        }
        ImGui::Spacing();

        // a pick in the viewport selected something: open the chain above it (and drop the filter that may hide it)
        if (ctx.revealSelection)
        {
            ctx.revealSelection = false;
            if (ctx.selection.Has())
            {
                m_Filter[0] = '\0';
                m_Model.RevealEntity(scene, ctx.selection.Get());
                m_ScrollToSelection = true;
            }
        }
        // the search is over: the tree opens where the one that was found is
        const bool filtering = m_Filter[0] != '\0';
        if (m_WasFiltering && !filtering && ctx.selection.Has())
        {
            m_Model.RevealEntity(scene, ctx.selection.Get());
            m_ScrollToSelection = true;
        }
        m_WasFiltering = filtering;
        m_Model.Rebuild(scene, m_Filter);
        HandleArrows(ctx);

        // ---- the rows ----
        const float footer = ImGui::GetTextLineHeight() + ImGui::GetStyle().ItemSpacing.y;
        ImGui::BeginChild("##rows", ImVec2(0, -footer), ImGuiChildFlags_None, ImGuiWindowFlags_NoNav);       // (the arrows are HandleArrows')

        const std::vector<HierarchyRow>& rows = m_Model.Rows();
        const float rowHeight = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y;

        if (rows.empty())
        {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, pal.textDim);
            ImGui::TextWrapped(m_Model.IsFiltering() ? "Nothing is called like that." : "The scene is empty.\nUse + or right click to create something.");
            ImGui::PopStyleColor();
        }

        if (m_ScrollToSelection)
        {
            m_ScrollToSelection = false;
            for (size_t i = 0; i < rows.size(); ++i)
                if (ctx.selection.IsPrimary(rows[i].entity))
                {
                    const float y = static_cast<float>(i) * rowHeight, height = ImGui::GetWindowHeight();
                    if (y < ImGui::GetScrollY() || y + rowHeight > ImGui::GetScrollY() + height)       // (one that can be seen stays where it is)
                        ImGui::SetScrollY(std::max(0.0f, y - height * 0.5f));
                    break;
                }
        }

        ImGuiListClipper clipper;                      // only the rows on screen are drawn: 2000 entities cost like 30
        clipper.Begin(static_cast<int>(rows.size()), rowHeight);
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
                DrawRow(ctx, rows[static_cast<size_t>(i)]);
        clipper.End();

        // the empty area below the rows: a click clears the selection, a drop makes the entity a root, right click creates
        ImVec2 rest = ImGui::GetContentRegionAvail();
        rest.y = std::max(rest.y, 32.0f);
        ImGui::InvisibleButton("##empty", rest);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyShift)
            ctx.selection.Clear();
        if (ImGui::BeginPopupContextItem("##emptyctx"))
        {
            DrawCreateMenu(ctx, Entity());
            ImGui::Separator();
            if (ImGui::MenuItem("Expand all"))   m_Model.SetSubtreeExpanded(scene, Entity(), true);
            if (ImGui::MenuItem("Collapse all")) m_Model.SetSubtreeExpanded(scene, Entity(), false);
            ImGui::EndPopup();
        }
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayload))
            {
                Entity dragged = FromPayload(scene, p);
                if (dragged.IsValid()) Move(Carried(ctx, dragged), Entity(), Entity());      // the end of the top level
            }
            ImGui::EndDragDropTarget();
        }

        ImGui::EndChild();
        DrawFooter(ctx);

        // ---- keyboard, while this window has focus and no text field is being edited ----
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput && ctx.selection.Has())
        {
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false))
                m_PendingDelete = true;
            if (ImGui::IsKeyPressed(ImGuiKey_F2, false))
                BeginRename(ctx.selection.Get());                          // the primary
            if (ImGui::IsKeyPressed(ImGuiKey_H, false) && !ImGui::GetIO().KeyCtrl)               // hide / show in the editor (as Unity's H)
            {
                const bool hide = !EditorFlags::HiddenHere(ctx.selection.Get());
                for (Entity e : ctx.selection.All()) EditorFlags::SetHidden(e, hide);
                ctx.MarkEdited();
            }
            if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_G, false))
                m_PendingGroup = true;
            if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false) && SceneEditing::CanDuplicateAny(scene, ctx.selection.All()))
                m_PendingDuplicate = true;
            if (ImGui::GetIO().KeyShift && !ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false)
                && SceneEditing::CanDuplicateLinkedAny(scene, ctx.selection.All()))
                m_PendingDuplicateLinked = true;
        }

        ImGui::End();
        ApplyPending(ctx);
    }

    void HierarchyPanel::DrawRow(EditorContext& ctx, const HierarchyRow& row)
    {
        Scene& scene = *ctx.scene;
        Entity e = row.entity;
        const EditorTheme::Palette& pal = EditorTheme::Colors();

        ImGui::PushID(static_cast<int>(entt::to_integral(e.Id())));

        const float rowH = ImGui::GetFrameHeight();
        const float indent = m_Model.IsFiltering() ? 0.0f : static_cast<float>(row.depth) * rowH * 0.8f;
        const float columnW = rowH;                                     // the lock and the eye, at the right edge
        const bool selected = ctx.selection.Is(e);
        const bool primary = ctx.selection.IsPrimary(e);                // the one the Inspector and the gizmo are about: a little stronger

        const ImVec2 rowMin = ImGui::GetCursorScreenPos();
        const float rowW = ImGui::GetContentRegionAvail().x;
        const ImVec2 bgMax(rowMin.x + rowW, rowMin.y + rowH);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const bool rowHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(rowMin, bgMax);   // (held: still hovered)

        // 1. the arrow (or nothing, keeping the names aligned). Alt+click opens or closes the whole subtree.
        ImGui::Dummy(ImVec2(indent, rowH));
        ImGui::SameLine(0.0f, 0.0f);
        const ImVec2 arrowPos = ImGui::GetCursorScreenPos();
        bool arrowHit = false;
        if (row.hasChildren && !m_Model.IsFiltering())
            arrowHit = ImGui::InvisibleButton("##arrow", ImVec2(rowH, rowH));
        else
            ImGui::Dummy(ImVec2(rowH, rowH));
        ImGui::SameLine(0.0f, 0.0f);
        if (arrowHit)
        {
            if (ImGui::GetIO().KeyAlt) m_Model.SetSubtreeExpanded(scene, e, !row.expanded);
            else                       m_Model.Toggle(e);
        }

        // 2. the row: one button for selecting / dragging / dropping / the context menu
        const float mainW = std::max(1.0f, rowW - indent - rowH - columnW * 2.0f);
        const ImVec2 mainPos = ImGui::GetCursorScreenPos();
        const bool renaming = m_RenameEntity == e;

        // background first, so the text drawn later is on top of it
        bool hovered = false, clicked = false;
        if (!renaming)
        {
            clicked = ImGui::InvisibleButton("##row", ImVec2(mainW, rowH));
            hovered = ImGui::IsItemHovered();
        }
        if (selected)
            dl->AddRectFilled(rowMin, bgMax, ImGui::ColorConvertFloat4ToU32(ImVec4(pal.accent.x, pal.accent.y, pal.accent.z, primary || ctx.selection.Count() == 1 ? 0.30f : 0.18f)), 3.0f);
        else if (rowHovered)
            dl->AddRectFilled(rowMin, bgMax, IM_COL32(255, 255, 255, 14), 3.0f);

        // arrow glyph
        if (row.hasChildren && !m_Model.IsFiltering())
            ImGui::RenderArrow(dl, ImVec2(arrowPos.x + rowH * 0.2f, arrowPos.y + rowH * 0.2f), ImGui::GetColorU32(ImGuiCol_Text),
                               row.expanded ? ImGuiDir_Down : ImGuiDir_Right, 0.6f);

        // icon, then the name: dim when the editor hides it (or its mesh is switched off), with the child count of a closed row
        const MeshRendererComponent* mesh = e.TryGet<MeshRendererComponent>();
        const bool dim = row.hidden || (mesh && !mesh->visible);
        const EditorIcons::Kind kind = KindOf(e);
        const float iconSize = rowH * 0.62f;
        ImVec4 iconColour = kind.color;
        if (dim) iconColour.w *= 0.45f;
        EditorIcons::Draw(dl, kind.icon, ImVec2(mainPos.x + rowH * 0.5f, mainPos.y + rowH * 0.5f), iconSize, ImGui::ColorConvertFloat4ToU32(iconColour));

        const NameComponent* nameComponent = e.TryGet<NameComponent>();
        const char* name = nameComponent ? nameComponent->name.c_str() : "(unnamed)";
        const ImVec2 textMin(mainPos.x + rowH + 2.0f, mainPos.y);

        if (renaming)
        {
            ImGui::SetCursorScreenPos(textMin);
            ImGui::SetNextItemWidth(std::max(1.0f, mainW - rowH - 2.0f));
            if (m_RenameFocus) { ImGui::SetKeyboardFocusHere(); m_RenameFocus = false; }
            const bool entered = ImGui::InputText("##rename", m_RenameBuffer, sizeof(m_RenameBuffer),
                                                  ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            const bool escaped = ImGui::IsItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape);
            if (entered && m_RenameBuffer[0])
            {
                e.Get<NameComponent>().name = m_RenameBuffer;
                ctx.MarkEdited();
            }
            if (entered || escaped || (!ImGui::IsItemActive() && !m_RenameFocus && ImGui::IsItemDeactivated()))
                m_RenameEntity = Entity();
        }
        else
        {
            const ImVec2 textMax(mainPos.x + mainW, mainPos.y + rowH);
            // what came from a prefab is tinted; what was added below a copy is not
            const auto between = [](const ImVec4& a, const ImVec4& b) { return ImVec4((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f, 1.0f); };
            ImGui::PushStyleColor(ImGuiCol_Text, dim ? pal.textDim : e.Has<PrefabComponent>() ? between(pal.text, pal.accent) : pal.text);
            ImGui::RenderTextClipped(textMin, textMax, name, nullptr, nullptr, ImVec2(0.0f, 0.5f));
            ImGui::PopStyleColor();
            float after = textMin.x + ImGui::CalcTextSize(name).x + ImGui::GetStyle().ItemSpacing.x;
            if (e.Has<LinkComponent>())                                    // a linked copy (Shift+D): two links of a chain
            {
                const float r = rowH * 0.13f, cy = mainPos.y + rowH * 0.5f;
                if (after + r * 5.0f < textMax.x)
                {
                    const ImU32 c = ImGui::ColorConvertFloat4ToU32(pal.accent);
                    dl->AddCircle(ImVec2(after + r * 1.2f, cy), r, c, 12, 1.5f);
                    dl->AddCircle(ImVec2(after + r * 2.6f, cy), r, c, 12, 1.5f);
                }
                after += r * 4.0f + ImGui::GetStyle().ItemSpacing.x;
            }
            if (m_Model.IsFiltering())                                      // a flat list: where it is
            {
                const std::string above = PathAbove(scene, e);
                if (!above.empty() && after < textMax.x)
                {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(pal.textDim.x, pal.textDim.y, pal.textDim.z, 0.75f));
                    ImGui::RenderTextEllipsis(dl, ImVec2(after, mainPos.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f), textMax, textMax.x, above.c_str(), nullptr, nullptr);
                    ImGui::PopStyleColor();
                }
            }
            if (row.hasChildren && !row.expanded && !m_Model.IsFiltering())
            {
                char count[16];
                snprintf(count, sizeof(count), "%d", row.children);
                const float at = after;
                if (at + ImGui::CalcTextSize(count).x < textMax.x)
                    dl->AddText(ImVec2(at, mainPos.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f), ImGui::ColorConvertFloat4ToU32(ImVec4(pal.textDim.x, pal.textDim.y, pal.textDim.z, 0.75f)), count);
            }
        }

        // 3. select / rename / expand
        if (clicked)
            SelectByClick(ctx, e);
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            if (row.hasChildren) m_Model.Toggle(e);
            else                 BeginRename(e);
        }
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !ctx.selection.Is(e))      // a right click inside the selection keeps it: the menu acts on all of it
        {
            ctx.hand.Clear();
            ctx.selection.Set(e);
            m_Anchor = e;
        }

        // 4. drag it: onto the middle of another row to make it a child, onto the top or bottom edge to put it before or after
        if (!renaming && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
        {
            const uint32_t id = entt::to_integral(e.Id());
            ImGui::SetDragDropPayload(kPayload, &id, sizeof(id));
            const size_t carried = Carried(ctx, e).size();
            if (carried > 1) ImGui::Text("%zu items", carried);
            else             ImGui::Text("%s", name);
            ImGui::EndDragDropSource();
        }
        if (!renaming && ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayload, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
            {
                const float y = ImGui::GetMousePos().y - rowMin.y;
                const Drop where = m_Model.IsFiltering() ? Drop::Into : y < rowH * 0.25f ? Drop::Before : y > rowH * 0.75f ? Drop::After : Drop::Into;
                const ImU32 line = ImGui::ColorConvertFloat4ToU32(pal.accent);
                if (where == Drop::Into)
                    dl->AddRect(rowMin, bgMax, line, 3.0f, 0, 2.0f);
                else
                {
                    const float ly = where == Drop::Before ? rowMin.y + 1.0f : bgMax.y - 1.0f;
                    const float lx = where == Drop::After && row.expanded ? mainPos.x + rowH * 0.8f : mainPos.x;   // (an open row: its first child)
                    dl->AddLine(ImVec2(lx, ly), ImVec2(bgMax.x, ly), line, 2.0f);
                    dl->AddCircleFilled(ImVec2(lx, ly), 3.0f, line);
                }

                Entity dragged = FromPayload(scene, p);
                if (p->IsDelivery() && dragged.IsValid() && !(dragged == e && where == Drop::Into))
                {
                    const Entity parentOfRow = scene.GetParent(e);
                    if (where == Drop::Into)
                        Move(Carried(ctx, dragged), e, Entity());
                    else if (where == Drop::Before)
                        Move(Carried(ctx, dragged), parentOfRow, e);
                    else if (row.expanded)                                   // after an open row: its first child
                        Move(Carried(ctx, dragged), e, scene.FirstChild(e));
                    else
                        Move(Carried(ctx, dragged), parentOfRow, parentOfRow.IsValid() ? scene.NextSibling(e) : scene.NextRoot(e));
                }
            }
            ImGui::EndDragDropTarget();
        }

        // 5. the context menu
        if (!renaming && ImGui::BeginPopupContextItem("##ctx", ImGuiPopupFlags_MouseButtonRight))
        {
            DrawRowMenu(ctx, row);
            ImGui::EndPopup();
        }

        // 6. the lock and the eye: shown while the row is under the mouse, or while they are on (a dim one: on through a parent)
        {
            const bool lockedHere = EditorFlags::LockedHere(e), hiddenHere = EditorFlags::HiddenHere(e);
            const float iconSize2 = rowH * 0.55f;
            const ImU32 inherited = ImGui::ColorConvertFloat4ToU32(pal.textDim);

            ImGui::SetCursorScreenPos(ImVec2(rowMin.x + rowW - columnW * 2.0f, rowMin.y));
            if (rowHovered || lockedHere)
            {
                if (EditorIcons::Button("##lock", lockedHere ? Icon::Lock : Icon::Unlock, false, lockedHere ? "Unlock: the viewport can pick and move it again" : "Lock: the viewport does not pick or move it", rowH))
                {
                    for (Entity c : Chosen(ctx, e)) EditorFlags::SetLocked(c, !lockedHere);
                    ctx.MarkEdited();
                }
            }
            else if (row.locked)
                EditorIcons::Draw(dl, Icon::Lock, ImVec2(rowMin.x + rowW - columnW * 1.5f, rowMin.y + rowH * 0.5f), iconSize2, inherited);

            ImGui::SetCursorScreenPos(ImVec2(rowMin.x + rowW - columnW, rowMin.y));
            if (rowHovered || hiddenHere)
            {
                if (EditorIcons::Button("##eye", hiddenHere ? Icon::EyeOff : Icon::Eye, false, hiddenHere ? "Show in the editor (H)" : "Hide in the editor (H); the game still shows it", rowH))
                {
                    for (Entity c : Chosen(ctx, e)) EditorFlags::SetHidden(c, !hiddenHere);
                    ctx.MarkEdited();
                }
            }
            else if (row.hidden)
                EditorIcons::Draw(dl, Icon::EyeOff, ImVec2(rowMin.x + rowW - columnW * 0.5f, rowMin.y + rowH * 0.5f), iconSize2, inherited);
        }

        // The next row starts exactly one row height below this one, whatever the widgets above did to the cursor
        // (the list clipper relies on every row having the same height).
        ImGui::SetCursorScreenPos(rowMin);
        ImGui::Dummy(ImVec2(rowW, rowH));
        ImGui::PopID();
    }

    void HierarchyPanel::DrawRowMenu(EditorContext& ctx, const HierarchyRow& row)
    {
        Scene& scene = *ctx.scene;
        Entity e = row.entity;
        // (a right click inside the selection keeps it, so these act on all of it)
        const std::vector<Entity> chosen = Chosen(ctx, e);

        if (ImGui::BeginMenu("Create child"))
        {
            DrawCreateMenu(ctx, e);
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Select children", nullptr, false, row.hasChildren))
        {
            std::vector<Entity> below;
            for (const Entity& c : chosen) Descendants(scene, c, below);
            if (!below.empty())
            {
                ctx.selection.SetMany(below);
                for (const Entity& c : chosen) m_Model.SetSubtreeExpanded(scene, c, true);
            }
        }
        if (ImGui::MenuItem("Go to it in the viewport", "F")) ctx.frameSelection = true;
        if (ImGui::MenuItem("Expand all", nullptr, false, row.hasChildren))   m_Model.SetSubtreeExpanded(scene, e, true);
        if (ImGui::MenuItem("Collapse all", nullptr, false, row.hasChildren)) m_Model.SetSubtreeExpanded(scene, e, false);
        if (ImGui::MenuItem("Put into a folder", "Ctrl+G")) m_PendingGroup = true;
        if (chosen.size() > 1)                                   // files that belong together, added at different places
        {
            const bool beside = std::all_of(chosen.begin(), chosen.end(), [&](const Entity& c) { return scene.GetParent(c) == scene.GetParent(e); });
            if (ImGui::MenuItem(("Put where '" + e.Get<NameComponent>().name + "' is").c_str(), nullptr, false, beside))
            {
                const TransformComponent to = e.Get<TransformComponent>();
                for (Entity c : chosen)
                {
                    TransformComponent& t = c.Get<TransformComponent>();
                    t.position = to.position;
                    t.rotation = to.rotation;
                    t.scale = to.scale;
                    t.MarkDirty();
                }
                ctx.MarkEdited();
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Position, rotation and size of this one for all that are selected: the parts of one\nbuilding, or a building and its lights, fit together again");
        }
        ImGui::Separator();

        const bool hiddenHere = EditorFlags::HiddenHere(e), lockedHere = EditorFlags::LockedHere(e);
        if (ImGui::MenuItem(hiddenHere ? "Show in editor" : "Hide in editor", "H"))
        {
            for (const Entity& c : chosen) EditorFlags::SetHidden(c, !hiddenHere);
            ctx.MarkEdited();
        }
        if (ImGui::MenuItem(lockedHere ? "Unlock" : "Lock"))
        {
            for (const Entity& c : chosen) EditorFlags::SetLocked(c, !lockedHere);
            ctx.MarkEdited();
        }
        ImGui::Separator();
        ViewAlignment::DrawMenuItems(ctx);                                // align selection / view, pilot
        ImGui::Separator();

        if (ImGui::MenuItem("Rename", "F2"))
            BeginRename(e);
        const bool canDuplicate = SceneEditing::CanDuplicateAny(scene, chosen);
        if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, canDuplicate))
            m_PendingDuplicate = true;
        if (!canDuplicate && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("The sky cannot be duplicated: there is one");
        const bool canLink = SceneEditing::CanDuplicateLinkedAny(scene, chosen);
        if (ImGui::MenuItem("Duplicate linked", "Shift+D", false, canLink))
            m_PendingDuplicateLinked = true;
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(canLink ? "A linked copy: the same object in another place. Change the mesh, the materials or the rock of\n"
                                        "one and every linked copy changes too; where each one is stays its own"
                                      : "A terrain, water and the sky cannot be linked");
        if (SceneEditing::AnyLinked(scene, chosen))
        {
            if (ImGui::MenuItem("Select linked"))
                ctx.selection.SetMany(SceneEditing::LinkedEntities(scene, chosen));
            if (ImGui::MenuItem("Unlink"))
                m_PendingUnlink = true;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Make it an object of its own: changing it no longer changes its linked copies");
        }
        ctx.prefabs.DrawMenuItems(ctx, chosen);
        const bool anyBelowAParent = std::any_of(chosen.begin(), chosen.end(), [&](const Entity& c) { return scene.GetParent(c).IsValid(); });
        if (ImGui::MenuItem("Unparent", nullptr, false, anyBelowAParent))
            Move(chosen, Entity(), Entity());
        ImGui::Separator();
        if (ImGui::MenuItem(chosen.size() > 1 ? "Delete selected" : "Delete", "Del"))
            m_PendingDelete = true;
    }

    // Up and down go through the rows as they are listed; right opens a row and then goes into it, left closes it and then goes to what it is under.
    void HierarchyPanel::HandleArrows(EditorContext& ctx)
    {
        const ImGuiIO& io = ImGui::GetIO();
        if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) || io.WantTextInput || io.KeyCtrl || io.KeyAlt || m_RenameEntity.IsValid()) return;
        if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) return;
        const bool up = ImGui::IsKeyPressed(ImGuiKey_UpArrow), down = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
        const bool left = ImGui::IsKeyPressed(ImGuiKey_LeftArrow), right = ImGui::IsKeyPressed(ImGuiKey_RightArrow);
        const std::vector<HierarchyRow>& rows = m_Model.Rows();
        if (!(up || down || left || right) || rows.empty()) return;

        const auto at = std::find_if(rows.begin(), rows.end(), [&](const HierarchyRow& r) { return r.entity == ctx.selection.Get(); });
        const auto go = [&](Entity e)
        {
            ctx.hand.Clear();
            if (io.KeyShift && (up || down)) ctx.selection.Add(e);
            else { ctx.selection.Set(e); m_Anchor = e; }
            m_ScrollToSelection = true;
        };
        if (at == rows.end()) { go(rows.front().entity); return; }
        const Entity e = at->entity;
        if (up && at != rows.begin()) go(std::prev(at)->entity);
        else if (down && std::next(at) != rows.end()) go(std::next(at)->entity);
        else if (right && at->hasChildren)
        {
            if (at->expanded) go(std::next(at)->entity);
            else { m_Model.SetExpanded(e, true); m_Model.Rebuild(*ctx.scene, m_Filter); }
        }
        else if (left && at->expanded) { m_Model.SetExpanded(e, false); m_Model.Rebuild(*ctx.scene, m_Filter); }
        else if (const Entity above = left && !m_Model.IsFiltering() ? ctx.scene->GetParent(e) : Entity(); above.IsValid()) go(above);
    }

    // How many there are, or were found, and how many are selected.
    void HierarchyPanel::DrawFooter(EditorContext& ctx)
    {
        std::string text = m_Model.IsFiltering() ? std::to_string(m_Model.Rows().size()) + " found of " + std::to_string(ctx.scene->EntityCount())
                                                 : std::to_string(ctx.scene->EntityCount()) + " objects";
        if (const size_t n = ctx.selection.Count()) text += ",  " + std::to_string(n) + " selected";
        ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::Colors().textDim);
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopStyleColor();
    }

    // What is selected goes into a new folder, which stands where the first of them stood. Nothing moves in the world.
    void HierarchyPanel::Group(EditorContext& ctx)
    {
        Scene& scene = *ctx.scene;
        std::vector<Entity> chosen;
        for (const Entity& e : ctx.selection.All())
        {
            bool below = false;                                             // it comes along with what it is under
            for (Entity p = scene.GetParent(e); p.IsValid() && !below; p = scene.GetParent(p)) below = ctx.selection.Is(p);
            if (!below) chosen.push_back(e);
        }
        if (chosen.empty()) return;
        Entity parent = scene.GetParent(chosen.front());
        for (const Entity& e : chosen) if (!(scene.GetParent(e) == parent)) parent = Entity();       // from different places: at the top
        std::string why;
        for (Entity e : chosen)
            if (!Prefabs::CanMove(scene, e, parent, &why)) { ctx.notice = "'" + e.Get<NameComponent>().name + "' stays where it is: " + why; return; }
        Entity folder = SceneEditing::CreateEmpty(scene, "Folder", parent);
        if (scene.GetParent(chosen.front()) == parent) scene.MoveSibling(folder, chosen.front());
        SceneEditing::MoveEntities(scene, chosen, folder, Entity());
        ctx.MarkEdited();
        m_Model.SetExpanded(folder, true);
        ctx.selection.Set(folder);
        m_Anchor = folder;
        ctx.revealSelection = true;
        BeginRename(folder);
    }

    void HierarchyPanel::DrawFilterMenu()
    {
        HierarchyFilter current = HierarchyFilter::Parse(m_Filter);
        auto write = [&]()
        {
            std::string text;
            for (const std::string& t : current.types) text += "t:" + t + " ";
            text += current.name;
            snprintf(m_Filter, sizeof(m_Filter), "%s", text.c_str());
        };
        ImGui::TextDisabled("Show only");
        for (const char* type : HierarchyTypes())
        {
            const auto found = std::find(current.types.begin(), current.types.end(), type);
            const bool on = found != current.types.end();
            if (ImGui::MenuItem(type, nullptr, on))
            {
                if (on) current.types.erase(found);
                else    current.types.push_back(type);
                write();
            }
        }
        if (!current.types.empty())
        {
            ImGui::Separator();
            if (ImGui::MenuItem("Every kind"))
            {
                current.types.clear();
                write();
            }
        }
    }

    void HierarchyPanel::Move(std::vector<Entity> entities, Entity parent, Entity before)
    {
        m_PendingMove = std::move(entities);
        m_PendingMoveParent = parent;
        m_PendingMoveBefore = before;
        m_HasPendingMove = true;
    }

    void HierarchyPanel::ApplyPending(EditorContext& ctx)
    {
        Scene& scene = *ctx.scene;

        if (m_PendingDuplicate || m_PendingDuplicateLinked || m_PendingDelete || m_PendingUnlink)
            ctx.MarkEdited();

        if (m_HasPendingMove)
        {
            m_HasPendingMove = false;
            std::string why;
            for (Entity e : m_PendingMove)
                if (e.IsValid() && !Prefabs::CanMove(scene, e, m_PendingMoveParent, &why)) { ctx.notice = "'" + e.Get<NameComponent>().name + "' stays where it is: " + why; break; }
            if (SceneEditing::MoveEntities(scene, m_PendingMove, m_PendingMoveParent, m_PendingMoveBefore) > 0)
            {
                ctx.MarkEdited();
                if (m_PendingMoveParent.IsValid()) m_Model.SetExpanded(m_PendingMoveParent, true);       // show where it went
            }
        }
        if (std::exchange(m_PendingGroup, false)) Group(ctx);
        if (m_PendingUnlink)
            SceneEditing::UnlinkEntities(scene, ctx.selection.All());
        if (m_PendingDuplicate || m_PendingDuplicateLinked)
        {
            const std::vector<Entity> copies = m_PendingDuplicateLinked ? SceneEditing::DuplicateLinkedEntities(scene, ctx.selection.All())
                                                                        : SceneEditing::DuplicateEntities(scene, ctx.selection.All());
            if (!copies.empty())
            {
                ctx.selection.SetMany(copies);                             // the copies are what is selected now
                m_Anchor = copies.back();
                ctx.revealSelection = true;
            }
        }
        if (m_PendingDelete)
            SceneEditing::DestroyEntities(scene, ctx.selection.All(), ctx.device);     // their descendants go with them; the selection reads as empty by itself

        m_PendingDelete = m_PendingDuplicate = m_PendingDuplicateLinked = m_PendingUnlink = false;
        m_PendingMove.clear();
        m_PendingMoveParent = m_PendingMoveBefore = Entity();
    }
}
