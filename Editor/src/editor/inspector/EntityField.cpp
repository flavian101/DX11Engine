#include "dxpch.h"
#include "EntityField.h"
#include "editor/EditorContext.h"
#include "editor/PropertyGrid.h"
#include "physics/TriggerComponent.h"
#include "scene/Components.h"
#include "scene/path/PathComponent.h"
#include "ui/ScreenComponents.h"

#include "imgui.h"

namespace DXEngine
{
    bool EntityField::Is(Entity e, LinkTo to)
    {
        if (!e.IsValid()) return false;
        switch (to)
        {
        case LinkTo::Anything: return true;
        case LinkTo::Trigger:  return e.Has<TriggerComponent>();
        case LinkTo::Path:     return e.Has<PathComponent>();
        case LinkTo::Menu:     return e.Has<ScreenMenuComponent>();
        }
        return false;
    }

    Entity EntityField::Of(Scene& scene, Uuid id, LinkTo to)
    {
        Entity e = id ? scene.FindByUuid(id) : Entity();
        return Is(e, to) ? e : Entity();
    }

    bool EntityField::Draw(EditorContext& ctx, const char* label, Uuid& id, LinkTo to, const char* tooltip, const char* none, Entity self)
    {
        Scene& scene = *ctx.scene;
        const Entity now = Of(scene, id, to);
        const std::string text = !id ? none : now.IsValid() ? scene.Registry().get<NameComponent>(now.Id()).name : "(missing)";
        const Uuid before = id;
        bool chosen = false;
        const auto choose = [&](Uuid other) { id = other; chosen = true; ctx.MarkEdited(); };

        PropertyGrid::Label(label, tooltip);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##waits", text.c_str()))
        {
            if (ImGui::Selectable(none, !before)) choose(Uuid());
            for (const auto [other, name] : scene.Registry().view<NameComponent>().each())
            {
                const Entity e = scene.Wrap(other);
                if (e == self || !Is(e, to)) continue;
                const Uuid uuid = scene.GetUuid(e);
                ImGui::PushID(static_cast<int>(static_cast<uint32_t>(other)));
                if (ImGui::Selectable(name.name.empty() ? "(no name)" : name.name.c_str(), uuid == before)) choose(uuid);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("DX_ENTITY"); p && p->DataSize == sizeof(uint32_t))      // (HierarchyPanel's)
                if (const Entity e = scene.Wrap(static_cast<entt::entity>(*static_cast<const uint32_t*>(p->Data))); e != self && Is(e, to)) choose(scene.GetUuid(e));
            ImGui::EndDragDropTarget();
        }
        return chosen;
    }
}
