#include "dxpch.h"
#include "InspectorPanel.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "PropertyGrid.h"
#include "SceneEditing.h"
#include "scene/ComponentRegistry.h"
#include "scene/ComponentSerialization.h"
#include "scene/EditorFlags.h"
#include "scene/LinkedCopies.h"
#include "scene/ReflectionProbeComponent.h"

#include "imgui.h"
#include <algorithm>
#include <cctype>
#include <string>

namespace DXEngine
{
    namespace
    {
        // A collapsible section header with, at its right, a "..." button that opens 'menuId' (a right click on the header does too)
        // and, when 'remove' is given, a close button: true in *remove when it was pressed.
        bool Section(const char* label, bool* remove, bool defaultOpen, const char* menuId)
        {
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_AllowOverlap | ImGuiTreeNodeFlags_SpanAvailWidth |
                                       ImGuiTreeNodeFlags_FramePadding;
            if (defaultOpen) flags |= ImGuiTreeNodeFlags_DefaultOpen;
            // the right edge of the CONTENT (inside the scrollbar), read before the header moves the cursor
            const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            const bool open = ImGui::TreeNodeEx(label, flags);
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup(menuId);
            const float h = ImGui::GetFrameHeight();
            ImGui::SameLine(right - h * (remove ? 2.0f : 1.0f));
            const ImVec2 at = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("##componentmenubutton", ImVec2(h, h))) ImGui::OpenPopup(menuId);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Reset, copy and paste values");
            const ImU32 dots = ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_Text : ImGuiCol_TextDisabled);
            for (int i = -1; i <= 1; ++i)                                     // a vertical "..." (a kebab menu)
                ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + h * 0.5f, at.y + h * 0.5f + i * h * 0.2f), h * 0.07f, dots);
            if (remove)
            {
                ImGui::SameLine(0.0f, 0.0f);
                if (EditorIcons::Button("##removecomponent", Icon::Close, false, "Remove component", h))
                    *remove = true;
            }
            return open;
        }

        // case-insensitive "contains" (an empty needle matches everything)
        bool Matches(const char* text, const char* needle)
        {
            std::string a = text, b = needle;
            const auto lower = [](std::string& s) { for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
            lower(a); lower(b);
            return a.find(b) != std::string::npos;
        }
    }

    InspectorPanel::InspectorPanel() : m_Editors(ComponentEditors::Default()) {}

    void InspectorPanel::OnImGui(EditorContext& ctx, bool* open)
    {
        if (open && !*open) return;
        if (!ImGui::Begin("Inspector", open))
        {
            ImGui::End();
            return;
        }

        m_Editors.AddDescribed();                       // (a game may register its components after this panel was made)
        Entity e = ctx.selection.Get();
        if (!e.IsValid())
        {
            const float w = ImGui::GetContentRegionAvail().x;
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ImGui::GetContentRegionAvail().y * 0.30f);
            const char* line1 = "Nothing selected";
            const char* line2 = "Click an object in the viewport or the hierarchy.";
            ImGui::SetCursorPosX((w - ImGui::CalcTextSize(line1).x) * 0.5f);
            ImGui::TextUnformatted(line1);
            ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::Colors().textDim);
            ImGui::PushTextWrapPos();
            ImGui::TextWrapped("%s", line2);
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
            ImGui::End();
            return;
        }

        // a new selection, or the same one with other values (undo): every editor forgets what belonged to the last one, the name field starts from the new name
        if (e != m_LastEntity || m_PutBack != ctx.putBack)
        {
            m_LastEntity = e;
            m_PutBack = ctx.putBack;
            m_EditingName = false;
            for (const auto& editor : m_Editors.All()) editor->OnSelect(e);
        }

        DrawHeader(ctx, e);
        if (ctx.selection.Count() > 1)
        {
            // the Inspector edits ONE entity: the primary. The gizmo, Delete, Duplicate and dragging in the hierarchy act on all.
            ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::Colors().textDim);
            ImGui::TextWrapped("%zu selected. Transform edits apply to all of them (a value marked \"mixed\" differs between them); the other sections show this one, the last selected. Reset and Paste values act on all.", ctx.selection.Count());
            ImGui::PopStyleColor();
        }
        ImGui::Spacing();

        // one section per component the entity has, in the registry's order
        m_Remove = nullptr;
        for (const auto& editor : m_Editors.All())
        {
            if (!editor->Has(e)) continue;
            ImGui::PushID(editor->Name());
            bool remove = false;
            const bool removable = editor->Removable(e);
            const bool open = Section(editor->Name(), removable ? &remove : nullptr, editor->DefaultOpen(), "##componentmenu");
            DrawComponentMenu(ctx, e, *editor);
            if (open)
            {
                editor->Draw(ctx, e);
                ImGui::TreePop();
            }
            if (remove) m_Remove = editor.get();
            ImGui::PopID();
            if (!e.IsValid()) break;                    // (a section may have deleted what it showed)
        }

        // a removal asked for by a close button: after everything was drawn
        if (m_Remove && e.IsValid())
        {
            m_Remove->Remove(ctx, e);
            m_Remove = nullptr;
            ctx.MarkEdited();
        }
        ImGui::End();
    }

    void InspectorPanel::DrawHeader(EditorContext& ctx, Entity e)
    {
        const EditorTheme::Palette& pal = EditorTheme::Colors();
        const float h = ImGui::GetFrameHeight();

        // kind icon
        Icon icon = Icon::Entity;
        ImVec4 color = pal.kindEmpty;
        if (const LightComponent* l = e.TryGet<LightComponent>())
        {
            icon = l->type == LightType::Directional ? Icon::Sun : l->type == LightType::Spot ? Icon::Spot : Icon::Light;
            color = pal.kindLight;
        }
        else if (e.Has<SkyboxComponent>())             { icon = Icon::Sky;       color = pal.kindSky; }
        else if (e.Has<ParticleEmitterComponent>())    { icon = Icon::Particles; color = pal.kindParticles; }
        else if (e.Has<CameraComponent>())             { icon = Icon::Camera;    color = pal.kindSky; }
        else if (e.Has<MeshRendererComponent>())       { icon = Icon::Mesh;      color = pal.kindMesh; }
        else if (e.Has<ScatterComponent>())            { icon = Icon::Grid;      color = pal.kindTexture; }
        else if (e.Has<ReflectionProbeComponent>())    { icon = Icon::Probe;     color = pal.kindProbe; }
        const ImVec2 p = ImGui::GetCursorScreenPos();
        EditorIcons::Draw(ImGui::GetWindowDrawList(), icon, ImVec2(p.x + h * 0.5f, p.y + h * 0.5f), h * 0.75f, ImGui::ColorConvertFloat4ToU32(color));
        ImGui::Dummy(ImVec2(h, h));
        ImGui::SameLine();

        // name (the buffer follows the component, except while the user is typing in it)
        NameComponent& name = e.Get<NameComponent>();
        if (!m_EditingName)
            snprintf(m_NameBuffer, sizeof(m_NameBuffer), "%s", name.name.c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputText("##name", m_NameBuffer, sizeof(m_NameBuffer)))
            name.name = m_NameBuffer;
        m_EditingName = ImGui::IsItemActive();

        if (ImGui::Button("Add component", ImVec2(-FLT_MIN, 0.0f)))
        {
            m_AddFilter[0] = '\0';
            ImGui::OpenPopup("##addcomponent");
        }
        if (AddComponentMenu(ctx, e)) ctx.MarkEdited();

        // a dim sub line: id and parent
        Entity parent = ctx.scene ? ctx.scene->GetParent(e) : Entity();
        ImGui::PushStyleColor(ImGuiCol_Text, pal.textDim);
        if (parent.IsValid())
            ImGui::Text("Entity %u   child of %s", static_cast<unsigned>(entt::to_integral(e.Id())), parent.Get<NameComponent>().name.c_str());
        else
            ImGui::Text("Entity %u", static_cast<unsigned>(entt::to_integral(e.Id())));
        ImGui::PopStyleColor();

        // ... and at its right the editor's marks (as in the Hierarchy): locked, hidden in the editor
        if (ctx.scene)
        {
            const bool locked = EditorFlags::LockedHere(e), hidden = EditorFlags::HiddenHere(e);
            const bool lockedAbove = !locked && EditorFlags::IsLocked(*ctx.scene, e), hiddenAbove = !hidden && EditorFlags::IsHidden(*ctx.scene, e);
            ImGui::SameLine(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - h * 2.0f);
            if (EditorIcons::Button("##lock", locked || lockedAbove ? Icon::Lock : Icon::Unlock, locked,
                                    locked ? "Locked: the viewport does not pick or move it. Click to unlock" : lockedAbove ? "Locked through a parent" : "Lock: the viewport does not pick or move it", h))
            {
                for (const Entity& s : ctx.selection.Is(e) ? ctx.selection.All() : std::vector<Entity>{ e }) EditorFlags::SetLocked(s, !locked);
                ctx.MarkEdited();
            }
            ImGui::SameLine(0.0f, 0.0f);
            if (EditorIcons::Button("##eye", hidden || hiddenAbove ? Icon::EyeOff : Icon::Eye, hidden,
                                    hidden ? "Hidden in the editor (the game shows it). Click to show" : hiddenAbove ? "Hidden through a parent" : "Hide in the editor; the game still shows it", h))
            {
                for (const Entity& s : ctx.selection.Is(e) ? ctx.selection.All() : std::vector<Entity>{ e }) EditorFlags::SetHidden(s, !hidden);
                ctx.MarkEdited();
            }
        }

        ctx.prefabs.DrawStrip(ctx, e);                      // a copy of a prefab: which one, and what it has of its own

        // a linked copy (Shift+D): one object in several places; how many, and the way out
        if (ctx.scene && e.Has<LinkComponent>())
        {
            const size_t places = LinkedCopies::Members(*ctx.scene, LinkedCopies::GroupOf(e)).size();
            ImGui::PushStyleColor(ImGuiCol_Text, pal.accent);
            ImGui::Text("Linked: one object in %zu places", places);
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("A change to its mesh, materials, rock or other components reaches every linked copy\n"
                                  "when the edit ends. Where each one is (and its name) is its own.");
            ImGui::SameLine();
            if (ImGui::SmallButton("Select linked"))
                ctx.selection.SetMany(SceneEditing::LinkedEntities(*ctx.scene, { e }));
            ImGui::SameLine();
            if (ImGui::SmallButton("Unlink"))
            {
                SceneEditing::UnlinkEntities(*ctx.scene, ctx.selection.Is(e) ? ctx.selection.All() : std::vector<Entity>{ e });
                ctx.MarkEdited();
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Make it an object of its own: changing it no longer changes the others");
        }
    }

    // The section header's menu. Reset and Paste values act on every selected entity that has the component (as Unity's do).
    void InspectorPanel::DrawComponentMenu(EditorContext& ctx, Entity e, IComponentEditor& editor)
    {
        if (!ImGui::BeginPopup("##componentmenu")) return;
        std::vector<Entity> targets;
        for (const Entity& s : ctx.selection.Count() > 1 && ctx.selection.Is(e) ? ctx.selection.All() : std::vector<Entity>{ e })
            if (editor.Has(s)) targets.push_back(s);
        const char* plain = "Its values hold assets (a mesh, a terrain, water): not copied or reset from here";

        if (ImGui::MenuItem(targets.size() > 1 ? "Reset all selected" : "Reset", nullptr, false, editor.CanReset()))
        {
            for (const Entity& t : targets) editor.Reset(ctx, t);
            ctx.MarkEdited();
        }
        if (!editor.CanReset() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", plain);
        ImGui::Separator();
        if (ImGui::MenuItem("Copy values", nullptr, false, editor.CanCopy()))
        {
            m_Clipboard = editor.CopyValues(e);
            m_ClipboardOf = &editor;
        }
        if (!editor.CanCopy() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", plain);
        const bool canPaste = editor.CanCopy() && m_Clipboard && m_ClipboardOf == &editor;
        if (ImGui::MenuItem(targets.size() > 1 ? "Paste values to all selected" : "Paste values", nullptr, false, canPaste))
        {
            for (const Entity& t : targets) editor.PasteValues(ctx, t, m_Clipboard.get());
            ctx.MarkEdited();
        }
        if (editor.CanCopy() && !canPaste && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(m_Clipboard ? "The values copied are a %s's" : "Copy the values of a %s first", m_Clipboard ? m_ClipboardOf->Name() : editor.Name());
        if (editor.Removable(e))
        {
            ImGui::Separator();
            if (ImGui::MenuItem("Remove component")) m_Remove = &editor;
        }
        ImGui::EndPopup();
    }

    // Whether the entity should have this component, and a file is missing for it.
    static bool IsNotLoaded(Entity e, const IComponentEditor& editor)
    {
        const UnloadedComponent* unloaded = e.TryGet<UnloadedComponent>();
        if (!unloaded) return false;
        return std::any_of(unloaded->parts.begin(), unloaded->parts.end(), [&](const UnloadedComponent::Part& part)
        {
            const ComponentType* type = ComponentRegistry::Get().FindByKey(part.key);
            return type && (type->name == std::string(editor.Name()) || part.key == editor.AlsoAdds()) && IsStillMeant(e, part);
        });
    }

    // What this entity can have and does not yet: a search field, then the editors that may add, by category. True when one was added.
    bool InspectorPanel::AddComponentMenu(EditorContext& ctx, Entity e)
    {
        if (!ImGui::BeginPopup("##addcomponent")) return false;
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(240.0f * EditorTheme::Scale());
        ImGui::InputTextWithHint("##search", "Search", m_AddFilter, sizeof(m_AddFilter));

        bool added = false, any = false;
        const ComponentCategory order[] = { ComponentCategory::General, ComponentCategory::Rendering, ComponentCategory::Lighting,
                                            ComponentCategory::Effects, ComponentCategory::Animation, ComponentCategory::World,
                                            ComponentCategory::Physics, ComponentCategory::Gameplay, ComponentCategory::Screen, ComponentCategory::Sound };
        for (const ComponentCategory category : order)
        {
            bool heading = false;
            for (const auto& editor : m_Editors.All())
            {
                if (editor->Category() != category || !editor->CanAdd(ctx, e) || !Matches(editor->Name(), m_AddFilter)) continue;
                if (!heading) { ImGui::SeparatorText(CategoryName(category)); heading = true; }
                any = true;
                if (IsNotLoaded(e, *editor))              // another one would take its place, and what is kept would be forgotten
                {
                    ImGui::TextDisabled("%s", editor->Name());
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("It has one that could not be loaded: find its file, or remove \"Not loaded\" first.");
                    continue;
                }
                if (editor->AddMenu(ctx, e)) { added = true; ImGui::CloseCurrentPopup(); }
            }
        }
        if (!any) ImGui::TextDisabled(m_AddFilter[0] ? "Nothing by that name" : "Nothing more to add here");
        ImGui::EndPopup();
        return added;
    }
}
