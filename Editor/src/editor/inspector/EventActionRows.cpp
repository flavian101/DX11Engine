#include "dxpch.h"
#include "EventActionRows.h"
#include "SoundField.h"
#include "editor/EditorContext.h"
#include "editor/PropertyGrid.h"
#include "editor/SceneEditing.h"
#include "editor/SoundCreation.h"
#include "game/EventActions.h"
#include "scene/animation/AnimationStates.h"
#include "scene/keyframes/Keyframes.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        const char* kDoes[] = { "Nothing (for a game's code)", "Particles", "Fires a signal", "Plays keyframes", "Sound" };

        template<typename T>
        void Targets(Scene& scene, Uuid& target, bool& changed)
        {
            for (const auto [id, component, name] : scene.Registry().view<T, NameComponent>().each())
            {
                const Uuid uuid = scene.GetUuid(scene.Wrap(id));
                ImGui::PushID(static_cast<int>(static_cast<uint32_t>(id)));
                if (ImGui::Selectable(name.name.empty() ? "(no name)" : name.name.c_str(), uuid == target)) { target = uuid; changed = true; }
                ImGui::PopID();
            }
        }
    }

    const char* EventActionRows::NameOf(EventDoes does) { return kDoes[static_cast<int>(does)]; }

    bool EventActionRows::Draw(EditorContext& ctx, Entity whose, EventAction& action, const char* nothing)
    {
        Scene& scene = *ctx.scene;
        bool changed = false;
        int does = static_cast<int>(action.does);
        const char* names[IM_ARRAYSIZE(kDoes)];
        std::copy(std::begin(kDoes), std::end(kDoes), names);
        if (nothing) names[0] = nothing;
        if (PropertyGrid::Combo("Does", does, names, IM_ARRAYSIZE(names))) { action.does = static_cast<EventDoes>(does); action.target = Uuid(); changed = true; }
        if (action.does == EventDoes::Nothing) return changed;

        const Entity named = action.target ? scene.FindByUuid(action.target) : Entity();
        const Entity found = EventActions::TargetOf(scene, whose, action);
        const auto nameOf = [&](Entity x) { const NameComponent* n = x.IsValid() ? scene.Registry().try_get<NameComponent>(x.Id()) : nullptr; return n && !n->name.empty() ? n->name : std::string("(no name)"); };
        const std::string text = action.target ? (named.IsValid() ? nameOf(named) : "(missing)") : found.IsValid() ? "Its own: " + nameOf(found) : "Its own: none";
        PropertyGrid::Label("Whose", "Its own: the first there is on this object or below it, or on its character. A copy of it then uses its own, too.");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##whose", text.c_str()))
        {
            if (ImGui::Selectable("Its own", !action.target)) { action.target = Uuid(); changed = true; }
            if (action.does == EventDoes::Particles)      Targets<ParticleEmitterComponent>(scene, action.target, changed);
            else if (action.does == EventDoes::Signal)    Targets<AnimationStatesComponent>(scene, action.target, changed);
            else if (action.does == EventDoes::Sound)     Targets<SoundComponent>(scene, action.target, changed);
            else                                          Targets<KeyframesComponent>(scene, action.target, changed);
            ImGui::EndCombo();
        }
        if (action.does == EventDoes::Particles)
        {
            float amount = static_cast<float>(action.amount);
            if (PropertyGrid::Float("How many", amount, 0.2f, 0.0f, static_cast<float>(EventAction::kMostParticles), "%.0f")) action.amount = static_cast<int>(std::lround(amount));
        }
        if (action.does == EventDoes::Sound && found.IsValid()) SoundField::Files(ctx, scene.Registry().get<SoundComponent>(found.Id()));
        if (action.does == EventDoes::Signal)
        {
            PropertyGrid::Label("Signal");
            ImGui::SetNextItemWidth(-FLT_MIN);
            const AnimationStatesComponent* s = found.IsValid() ? scene.Registry().try_get<AnimationStatesComponent>(found.Id()) : nullptr;
            const auto isSignal = [](const AnimationValue& v) { return v.kind == AnimationValueKind::Signal; };
            const AnimationValue* v = s ? AnimationStates::FindValue(*s, action.signal) : nullptr;
            if (ImGui::BeginCombo("##signal", action.signal.empty() ? "Choose a signal" : v && isSignal(*v) ? action.signal.c_str() : (action.signal + " (missing)").c_str()))
            {
                if (s) for (const AnimationValue& x : s->values) if (isSignal(x) && ImGui::Selectable(x.name.c_str(), x.name == action.signal)) { action.signal = x.name; changed = true; }
                if (!s || std::ranges::none_of(s->values, isSignal)) ImGui::TextDisabled("There are no signals");
                ImGui::EndCombo();
            }
        }
        return changed;
    }

    bool EventActionRows::Below(EditorContext& ctx, Entity whose, EventAction& action, const Gives& gives, const char* next)
    {
        Scene& scene = *ctx.scene;
        if (action.does == EventDoes::Nothing) return false;
        if (EventActions::TargetOf(scene, whose, action).IsValid())
        {
            if (action.does != EventDoes::Particles && action.does != EventDoes::Signal) return false;
            if (ImGui::Button("Try it")) EventActions::Do(scene, whose, action);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Now, here in the editor. By itself it happens only while the game runs.");
            PropertyGrid::SameLineIfFits(next);
            return false;
        }
        bool changed = false;
        if (action.does == EventDoes::Particles)
        {
            if (ImGui::Button("Give it dust")) { SceneEditing::CreateParticleEmitter(scene, SceneEditing::EmitterPreset::Dust, whose); changed = true; }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", gives.dust);
        }
        else if (action.does == EventDoes::Sound)
        {
            if (ImGui::Button("Give it a sound"))
            {
                Entity sound = SoundCreation::Create(scene, SoundCreation::Kind::WhenAsked, whose);
                sound.Get<NameComponent>().name = gives.soundName;
                changed = true;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", gives.sound);
        }
        else
        {
            PropertyGrid::Note(action.does == EventDoes::Signal ? "There are no Animation states to fire it in." : "There are no Keyframes on it: choose whose.");
            return false;
        }
        if (changed) action.target = Uuid();
        PropertyGrid::SameLineIfFits(next);
        return changed;
    }
}
