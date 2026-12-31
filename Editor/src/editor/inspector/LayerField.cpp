#include "dxpch.h"
#include "LayerField.h"
#include "editor/EditorContext.h"
#include "editor/PropertyGrid.h"
#include "imgui.h"
#include <algorithm>

namespace DXEngine
{
    namespace
    {
        std::string NameOf(const PhysicsLayers& layers, const std::string& id)
        {
            const int layer = layers.Find(id);
            return layer >= 0 ? layers.All()[static_cast<size_t>(layer)].name : "'" + id + "' (not in this project)";
        }

        void EditThem(EditorContext& ctx)
        {
            ImGui::Separator();
            if (ImGui::Selectable("Edit layers...")) ctx.showPhysicsLayers = true;
        }
    }

    bool LayerField::One(EditorContext& ctx, const char* label, std::string& id, const std::string& usual, const char* tooltip)
    {
        const PhysicsLayers& layers = ctx.layers;
        const std::string now = id.empty() ? usual : id;
        bool chosen = false;
        PropertyGrid::Label(label, tooltip);
        ImGui::PushID(label);
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool open = ImGui::BeginCombo("##v", NameOf(layers, now).c_str());
        if (!open && layers.Find(now) < 0 && ImGui::IsItemHovered()) ImGui::SetTooltip("The project has no such layer (any more): it counts as %s", NameOf(layers, usual).c_str());
        if (open)
        {
            for (int i = 0; i < layers.Count(); ++i)
            {
                const PhysicsLayers::Layer& layer = layers.All()[static_cast<size_t>(i)];
                if (i == PhysicsLayers::kCamera && layer.id != now) continue;              // (nothing is on it)
                ImGui::PushID(i);
                if (ImGui::Selectable(layer.name.c_str(), layer.id == now) && layer.id != now)
                {
                    id = layer.id == usual ? std::string() : layer.id;
                    chosen = true;
                }
                ImGui::PopID();
            }
            EditThem(ctx);
            ImGui::EndCombo();
        }
        ImGui::PopID();
        if (chosen) ctx.MarkEdited();
        return chosen;
    }

    bool LayerField::Several(EditorContext& ctx, const char* label, std::vector<std::string>& ids, const char* none, const char* tooltip)
    {
        const PhysicsLayers& layers = ctx.layers;
        std::string text;
        for (const std::string& id : ids) text += (text.empty() ? "" : ", ") + NameOf(layers, id);
        bool changed = false;
        PropertyGrid::Label(label, tooltip);
        ImGui::PushID(label);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##v", ids.empty() ? none : text.c_str()))
        {
            int row = 0;
            const auto entry = [&](const std::string& id)
            {
                const auto at = std::ranges::find(ids, id);
                ImGui::PushID(row++);
                if (ImGui::Selectable(NameOf(layers, id).c_str(), at != ids.end(), ImGuiSelectableFlags_NoAutoClosePopups))
                {
                    if (at != ids.end()) ids.erase(at); else ids.push_back(id);
                    changed = true;
                }
                ImGui::PopID();
            };
            const std::vector<std::string> before = ids;
            for (int i = 0; i < layers.Count(); ++i)
                if (const std::string& id = layers.All()[static_cast<size_t>(i)].id; i != PhysicsLayers::kCamera || std::ranges::find(before, id) != before.end()) entry(id);
            for (const std::string& id : before) if (layers.Find(id) < 0) entry(id);        // (so that it can be taken out)
            EditThem(ctx);
            ImGui::EndCombo();
        }
        ImGui::PopID();
        if (changed) ctx.MarkEdited();
        return changed;
    }
}
