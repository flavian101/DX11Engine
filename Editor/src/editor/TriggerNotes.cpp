#include "dxpch.h"
#include "editor/TriggerNotes.h"
#include "audio/SoundComponents.h"
#include "physics/Triggers.h"
#include "physics/TriggerComponent.h"
#include "scene/ComponentRegistry.h"
#include "scene/Components.h"
#include "scene/SceneDoorComponent.h"
#include "scene/animation/AnimationStates.h"
#include "scene/keyframes/KeyframesComponent.h"
#include "scene/path/PathComponent.h"
#include "ui/ScreenComponents.h"

namespace DXEngine
{
    std::vector<std::string> TriggerNotes(Scene& scene, Entity trigger)
    {
        std::string moves, animates, hears, starts, sees, others;
        bool space = false, door = false, any = false;
        for (const Triggers::Waiting& w : Triggers::WaitingFor(scene, trigger))
        {
            const auto is = [&]<class... T>() { return ((w.what->id == entt::type_hash<T>::value()) || ...); };
            const NameComponent* name = w.who.TryGet<NameComponent>();
            const auto add = [&](std::string& to, const std::string& more = "") { to += (to.empty() ? "" : ", ") + (name ? name->name : std::string("?")) + more; };
            any = true;
            if (is.operator()<SoundSpaceComponent>())                                                    space = true;
            else if (is.operator()<SceneDoorComponent>())                                                door = true;
            else if (is.operator()<MoverComponent, PathFollowerComponent, KeyframesComponent>())         add(moves);
            else if (is.operator()<AnimationStatesComponent>())                                          add(animates);
            else if (is.operator()<SoundComponent>())                                                    add(hears);
            else if (is.operator()<ParticleEmitterComponent>())                                          add(starts);
            else if (is.operator()<ScreenRectComponent>())                                               add(sees);
            else                                                                                         add(others, " (" + w.what->name + ")");      // (a game's own)
        }

        const TriggerComponent* t = trigger.TryGet<TriggerComponent>();
        if (t && !t->characters && !t->things) return { space ? "It is the shape of a Sound Space." : "It notices nobody." };
        if (!any) return { "Nothing waits for it yet: a Mover can (Waits for), a Follow path, Keyframes, a Particle emitter, a Sound, a Screen Rect, a value of Animation states, and a Scene Door." };
        std::vector<std::string> notes;
        const auto say = [&](const char* what, const std::string& who) { if (!who.empty()) notes.push_back(what + who); };
        say("Somebody inside moves: ", moves);
        say("Somebody inside changes the animation of: ", animates);
        say("Somebody inside hears: ", hears);
        if (space) notes.push_back("It is the shape of a Sound Space, too.");
        say("Somebody inside starts: ", starts);
        say("Somebody inside sees: ", sees);
        say("It is waited for by: ", others);
        if (door) notes.push_back("Who goes in goes on in another scene (Scene Door).");
        return notes;
    }
}
