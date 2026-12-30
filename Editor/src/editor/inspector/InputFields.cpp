#include "dxpch.h"
#include "InputFields.h"
#include "editor/EditorContext.h"
#include "editor/EditorTheme.h"
#include "editor/PropertyGrid.h"
#include "game/AnimationSources.h"
#include "input/InputActions.h"
#include "scene/LinkedCopies.h"

#include "imgui.h"
#include <algorithm>

namespace DXEngine
{
    static int Grow(ImGuiInputTextCallbackData* data)
    {
        if (data->EventFlag != ImGuiInputTextFlags_CallbackResize) return 0;
        std::string& s = *static_cast<std::string*>(data->UserData);
        s.resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = s.data();
        return 0;
    }

    bool InputFields::Text(const char* id, std::string& text)
    {
        ImGui::SetNextItemWidth(-FLT_MIN);
        return ImGui::InputText(id, text.data(), text.capacity() + 1, ImGuiInputTextFlags_CallbackResize, Grow, &text);
    }

    bool InputFields::Lines(const char* id, std::string& text, float height)
    {
        return ImGui::InputTextMultiline(id, text.data(), text.capacity() + 1, ImVec2(-FLT_MIN, height), ImGuiInputTextFlags_CallbackResize, Grow, &text);
    }

    bool InputFields::OneKey(const char* id, int& key, bool mouse, const char* none)
    {
        bool changed = false;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (!ImGui::BeginCombo(id, key ? InputKeys::NameOf(key) : none, ImGuiComboFlags_HeightLarge)) return false;
        if (ImGui::Selectable(none, key == 0)) { changed = key != 0; key = 0; }
        int count = 0;
        const InputKeys::Key* keys = InputKeys::All(count);
        for (int i = 0; i < count; ++i)
            if ((mouse || !InputKeys::IsMouse(keys[i].code)) && ImGui::Selectable(keys[i].name, key == keys[i].code)) { changed = key != keys[i].code; key = keys[i].code; }
        ImGui::EndCombo();
        return changed;
    }

    bool InputFields::SeveralKeys(const char* id, std::vector<int>& chosen)
    {
        bool changed = false;
        if (!ImGui::BeginCombo(id, InputActions::KeysText({ {}, chosen }).c_str(), ImGuiComboFlags_HeightLarge)) return false;
        int count = 0;
        const InputKeys::Key* keys = InputKeys::All(count);
        for (int i = 0; i < count; ++i)
        {
            const auto at = std::ranges::find(chosen, keys[i].code);
            if (!ImGui::Selectable(keys[i].name, at != chosen.end(), ImGuiSelectableFlags_DontClosePopups)) continue;
            if (at != chosen.end()) chosen.erase(at); else chosen.push_back(keys[i].code);
            changed = true;
        }
        ImGui::EndCombo();
        return changed;
    }

    Entity InputFields::OwnerFor(Scene& scene, Entity entity)
    {
        const Entity owner = InputActions::OwnerOf(scene, entity);
        return owner.IsValid() ? owner : AnimationSources::BodyOf(scene, entity);
    }

    void InputFields::Need(Scene& scene, Entity entity, const std::string& name)
    {
        const InputActionsComponent* there = InputActions::Of(scene, entity);
        if (name.empty() || InputActions::Find(there, name)) return;
        const int key = InputActions::SuggestKey(there, name);
        Entity owner = OwnerFor(scene, entity);
        InputActionsComponent& own = owner.Has<InputActionsComponent>() ? owner.Get<InputActionsComponent>() : owner.Add<InputActionsComponent>();
        InputAction& made = InputActions::Edit(own, name);
        if (key) made.keys = { key };
        LinkedCopies::SyncFrom(scene, { owner });
    }

    bool InputFields::Action(EditorContext& ctx, Entity entity, std::string& action, const std::string& fresh)
    {
        Scene& scene = *ctx.scene;
        bool changed = false;
        const InputActionsComponent* own = InputActions::Of(scene, entity);
        const InputAction* now = InputActions::Find(own, action);
        PropertyGrid::Label("Action", "What the player does, by name: the Input Actions component of its character has them");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##action", action.empty() ? "Choose an action" : now ? action.c_str() : (action + " (missing)").c_str(), ImGuiComboFlags_HeightLarge))
        {
            const auto row = [&](const InputAction& a)
            {
                ImGui::PushID(a.name.c_str());
                if (ImGui::Selectable("##row", a.name == action)) { changed |= a.name != action; action = a.name; }
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::TextUnformatted(a.name.c_str());
                ImGui::SameLine();
                ImGui::TextDisabled("%s", InputActions::KeysText(a).c_str());
                ImGui::PopID();
            };
            const std::string offered = !action.empty() && !now ? action : fresh;            // (one that is missing: it can be made)
            if (!offered.empty() && !InputActions::Find(own, offered))
            {
                if (ImGui::Selectable(("New: " + offered).c_str())) { Need(scene, entity, offered); own = InputActions::Of(scene, entity); action = offered; changed = true; }
                ImGui::Separator();
            }
            if (own) for (const InputAction& a : own->actions) if (!InputActions::IsStandard(a.name)) row(a);
            for (const InputAction& a : InputActions::Standard()) row(*InputActions::Find(own, a.name));
            ImGui::EndCombo();
        }
        now = InputActions::Find(InputActions::Of(scene, entity), action);
        if (now)
        {
            PropertyGrid::Label("Key", "Any of them does it");
            ImGui::SetNextItemWidth(-FLT_MIN);
            std::vector<int> keys = now->keys;
            if (SeveralKeys("##keys", keys))
            {
                Entity owner = OwnerFor(scene, entity);
                InputActions::Edit(owner.Has<InputActionsComponent>() ? owner.Get<InputActionsComponent>() : owner.Add<InputActionsComponent>(), action).keys = std::move(keys);
                LinkedCopies::SyncFrom(scene, { owner });
                ctx.MarkEdited();
            }
        }
        if (changed) ctx.MarkEdited();
        return changed;
    }
}
