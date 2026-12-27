#include "dxpch.h"
#include "TriggerField.h"
#include "editor/EditorContext.h"
#include "editor/PropertyGrid.h"
#include "physics/TriggerComponent.h"
#include "scene/Components.h"

#include "imgui.h"

namespace DXEngine
{
    Entity TriggerField::Of(Scene& scene, Uuid trigger)
    {
        Entity e = trigger ? scene.FindByUuid(trigger) : Entity();
        return e.IsValid() && e.Has<TriggerComponent>() ? e : Entity();
    }

    void TriggerField::Draw(EditorContext& ctx, Uuid& trigger, const char* tooltip, const char* none, const char* label)
    {
        Scene& scene = *ctx.scene;
        const Entity now = Of(scene, trigger);
        const std::string text = !trigger ? none : now.IsValid() ? scene.Registry().get<NameComponent>(now.Id()).name : "(missing)";
        PropertyGrid::Label(label, tooltip);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##waits", text.c_str()))
        {
            if (ImGui::Selectable(none, !trigger)) { trigger = Uuid(); ctx.MarkEdited(); }
            for (const auto [id, component, name] : scene.Registry().view<TriggerComponent, NameComponent>().each())
            {
                const Uuid uuid = scene.GetUuid(scene.Wrap(id));
                ImGui::PushID(static_cast<int>(static_cast<uint32_t>(id)));
                if (ImGui::Selectable(name.name.empty() ? "(no name)" : name.name.c_str(), uuid == trigger)) { trigger = uuid; ctx.MarkEdited(); }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("DX_ENTITY"); p && p->DataSize == sizeof(uint32_t))      // (HierarchyPanel's)
                if (const entt::entity id = static_cast<entt::entity>(*static_cast<const uint32_t*>(p->Data)); scene.Registry().valid(id) && scene.Registry().all_of<TriggerComponent>(id))
                {
                    trigger = scene.GetUuid(scene.Wrap(id));
                    ctx.MarkEdited();
                }
            ImGui::EndDragDropTarget();
        }
    }
}
