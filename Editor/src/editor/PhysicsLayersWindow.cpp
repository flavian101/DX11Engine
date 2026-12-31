#include "dxpch.h"
#include "PhysicsLayersWindow.h"
#include "EditorTheme.h"
#include "PropertyGrid.h"
#include "inspector/InputFields.h"
#include "physics/TriggerComponent.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/scatter/ScatterComponent.h"
#include "imgui.h"
#include <algorithm>

namespace DXEngine
{
    namespace
    {
        // Characters are not found by each other nor by the camera so far: a tick there would promise what does not happen
        bool NotYet(int a, int b)
        {
            const auto one = [](int layer) { return layer == PhysicsLayers::kCharacters || layer == PhysicsLayers::kCamera; };
            return one(a) && one(b);
        }

        const char* WhatIsOnIt(int layer)
        {
            switch (layer)
            {
            case PhysicsLayers::kWorld:      return "Colliders, the ground and scattered things that chose no other layer";
            case PhysicsLayers::kThings:     return "What has a Rigid Body and chose no other layer. Particles that bounce meet what it meets";
            case PhysicsLayers::kCharacters: return "Character Controllers that chose no other layer";
            default:                         return "Nothing is on it. Its ticks say what stops the camera of a Spring Arm, and what muffles a sound behind it";
            }
        }
    }

    size_t PhysicsLayersWindow::UsedBy(Scene& scene, const std::string& id)
    {
        size_t n = 0;
        entt::registry& registry = scene.Registry();
        for (auto [e, c] : registry.view<ColliderComponent>().each()) n += c.layer == id;
        for (auto [e, c] : registry.view<CharacterControllerComponent>().each()) n += c.layer == id;
        for (auto [e, t] : registry.view<TriggerComponent>().each()) n += std::ranges::find(t.only, id) != t.only.end();
        for (auto [e, s] : registry.view<ScatterComponent>().each()) n += std::ranges::any_of(s.items, [&](const ScatterItem& item) { return item.layer == id; });
        return n;
    }

    bool PhysicsLayersWindow::Taken(const std::string& name, int but) const
    {
        const auto& all = m_Layers.Now().All();
        for (size_t i = 0; i < all.size(); ++i) if (static_cast<int>(i) != but && all[i].name == name) return true;
        return false;
    }

    void PhysicsLayersWindow::OnImGui(const std::string& projectRoot, Scene* scene, bool playing, bool& open, const std::function<void(const std::string&)>& log)
    {
        if (!open) { if (m_Layers.Changed()) m_Layers.Keep(log); m_Naming = -1; return; }
        const ImGuiViewport* view = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(view->WorkPos.x + view->WorkSize.x * 0.5f, view->WorkPos.y + view->WorkSize.y * 0.4f), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
        if (ImGui::Begin(kWindowTitle, &open, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize))
        {
            m_Layers.Of(projectRoot);
            if (!m_Layers.HasFile()) ImGui::TextDisabled("There is no project to keep them.");
            else
            {
                Table(scene);
                NewOne();
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::max(ImGui::GetContentRegionAvail().x, 340.0f * EditorTheme::Scale()));
                ImGui::TextDisabled("A tick: they collide. Which layer an object is on is said in its Inspector. The table is kept with the project; Build Game gives it to the game.");
                if (playing) ImGui::TextDisabled("The game that runs keeps the table it started with: what is changed now counts from the next Play.");
                ImGui::PopTextWrapPos();
            }
        }
        ImGui::End();
        if (m_Layers.Changed() && !ImGui::IsAnyItemActive()) m_Layers.Keep(log);
    }

    // A row and a column for each, the columns from the last to the first: every two meet in one place only.
    void PhysicsLayersWindow::Table(Scene* scene)
    {
        const PhysicsLayers& layers = m_Layers.Now();
        const int count = layers.Count();
        const float scale = EditorTheme::Scale();
        int remove = -1;
        if (!ImGui::BeginTable("layers", count + 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_HighlightHoveredColumn)) return;
        ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoHeaderLabel, 150.0f * scale);
        for (int c = count - 1; c >= 0; --c)
            ImGui::TableSetupColumn(layers.All()[static_cast<size_t>(c)].name.c_str(), ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_AngledHeader, ImGui::GetFrameHeight());
        ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoHeaderLabel);
        ImGui::TableAngledHeadersRow();

        for (int r = 0; r < count; ++r)
        {
            const PhysicsLayers::Layer layer = layers.All()[static_cast<size_t>(r)];
            ImGui::PushID(r);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (r < PhysicsLayers::kBuiltIn)
            {
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(layer.name.c_str());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", WhatIsOnIt(r));
            }
            else
            {
                std::string text = m_Naming == r ? m_Name : layer.name;
                ImGui::SetNextItemWidth(-FLT_MIN);
                InputFields::Text("##name", text);
                if (ImGui::IsItemHovered() && !ImGui::IsItemActive()) ImGui::SetTooltip("Its name. In code and in scene files it is always \"%s\"", layer.id.c_str());
                if (ImGui::IsItemActive()) { m_Naming = r; m_Name = text; }
                else if (m_Naming == r)
                {
                    m_Naming = -1;
                    // (a name that is there already would be two of the same in every list: it stays as it was)
                    if (PhysicsLayers renamed = layers; text != layer.name && renamed.Rename(r, text) && !Taken(renamed.All()[static_cast<size_t>(r)].name, r)) m_Layers.Change() = renamed;
                }
            }

            for (int c = count - 1; c >= 0; --c)
            {
                ImGui::TableNextColumn();
                if (c < r || (r == PhysicsLayers::kCamera && c == PhysicsLayers::kCamera)) continue;
                const std::string& other = layers.All()[static_cast<size_t>(c)].name;
                bool meets = layers.Meets(r, c);
                const bool notYet = NotYet(r, c);
                ImGui::PushID(c);
                ImGui::BeginDisabled(notYet);
                if (ImGui::Checkbox("##meets", &meets)) m_Layers.Change().SetMeets(r, c, meets);
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                {
                    if (notYet) ImGui::SetTooltip("Characters do not stop each other, nor the camera, so far");
                    else if (r == c) ImGui::SetTooltip(meets ? "%s: they collide with each other" : "%s: they pass through each other", layer.name.c_str());
                    else ImGui::SetTooltip(meets ? "%s and %s collide" : "%s and %s pass through each other", layer.name.c_str(), other.c_str());
                }
                ImGui::PopID();
            }

            ImGui::TableNextColumn();
            if (r >= PhysicsLayers::kBuiltIn)
            {
                if (ImGui::Button("X")) ImGui::OpenPopup("remove");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this layer");
                if (ImGui::BeginPopup("remove"))
                {
                    const size_t used = scene ? UsedBy(*scene, layer.id) : 0;
                    ImGui::Text("Remove the layer '%s'?", layer.name.c_str());
                    if (used == 1) ImGui::TextDisabled("One object of this scene names it.");
                    else if (used > 1) ImGui::TextDisabled("%zu objects of this scene name it.", used);
                    ImGui::TextDisabled("An object on a layer that is gone is on the usual one again: World, Things or Characters.\nIt cannot be undone.");
                    if (ImGui::Button("Remove it")) { remove = r; ImGui::CloseCurrentPopup(); }
                    ImGui::SameLine();
                    if (ImGui::Button("Keep it")) ImGui::CloseCurrentPopup();
                    ImGui::EndPopup();
                }
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
        if (remove >= 0) { m_Layers.Change().Remove(remove); m_Naming = -1; }
    }

    void PhysicsLayersWindow::NewOne()
    {
        const bool full = m_Layers.Now().Count() >= PhysicsLayers::kMost;
        PhysicsLayers with = m_Layers.Now();
        const int made = with.Add(m_New);
        const bool taken = made >= 0 && Taken(with.All()[static_cast<size_t>(made)].name);
        ImGui::BeginDisabled(full);
        ImGui::SetNextItemWidth(150.0f * EditorTheme::Scale());
        ImGui::InputTextWithHint("##new", "A new layer", m_New, sizeof m_New);
        const bool entered = ImGui::IsItemDeactivated() && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter));
        ImGui::SameLine();
        ImGui::BeginDisabled(made < 0 || taken);
        if ((ImGui::Button("Add") || entered) && made >= 0 && !taken) { m_Layers.Change() = with; m_New[0] = 0; }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(full ? "There are no more than 16" : taken ? "There is one of that name" : "It meets what World meets, until you take a tick away");
    }
}
