#include "dxpch.h"
#include "InspectorPanel.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "PropertyGrid.h"

#include "imgui.h"
#include <algorithm>
#include <cctype>
#include <string>

namespace DXEngine
{
    namespace
    {
        // A collapsible section header. 'remove' (optional) adds a close button at the right: true when it was pressed.
        bool Section(const char* label, bool* remove, bool defaultOpen = true)
        {
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_AllowOverlap | ImGuiTreeNodeFlags_SpanAvailWidth |
                                       ImGuiTreeNodeFlags_FramePadding;
            if (defaultOpen) flags |= ImGuiTreeNodeFlags_DefaultOpen;
            // the right edge of the CONTENT (inside the scrollbar), read before the header moves the cursor
            const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
            const bool open = ImGui::TreeNodeEx(label, flags);
            if (remove)
            {
                const float h = ImGui::GetFrameHeight();
                ImGui::SameLine(right - h);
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

        // a new selection: every editor forgets what belonged to the last one, the name field starts from the new name
        if (e != m_LastEntity)
        {
            m_LastEntity = e;
            m_EditingName = false;
            for (const auto& editor : m_Editors.All()) editor->OnSelect(e);
        }

        DrawHeader(ctx, e);
        if (ctx.selection.Count() > 1)
        {
            // the Inspector edits ONE entity: the primary. The gizmo, Delete, Duplicate and dragging in the hierarchy act on all.
            ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::Colors().textDim);
            ImGui::TextWrapped("%zu selected. The values below belong to this one (the last selected); Delete, Duplicate, the gizmo and dragging act on all of them.", ctx.selection.Count());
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
            if (Section(editor->Name(), removable ? &remove : nullptr, editor->DefaultOpen()))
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
                                            ComponentCategory::Gameplay };
        for (const ComponentCategory category : order)
        {
            bool heading = false;
            for (const auto& editor : m_Editors.All())
            {
                if (editor->Category() != category || !editor->CanAdd(ctx, e) || !Matches(editor->Name(), m_AddFilter)) continue;
                if (!heading) { ImGui::SeparatorText(CategoryName(category)); heading = true; }
                any = true;
                if (editor->AddMenu(ctx, e)) { added = true; ImGui::CloseCurrentPopup(); }
            }
        }
        if (!any) ImGui::TextDisabled(m_AddFilter[0] ? "Nothing by that name" : "Nothing more to add here");
        ImGui::EndPopup();
        return added;
    }
}
