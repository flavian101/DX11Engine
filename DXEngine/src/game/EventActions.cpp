#include "dxpch.h"
#include "game/EventActions.h"
#include "audio/SoundComponents.h"
#include "game/AnimationSources.h"
#include "scene/AnimationSystem.h"
#include "scene/animation/AnimationStates.h"
#include "scene/keyframes/Keyframes.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        template<typename T>
        bool Waits(const T&) { return true; }
        bool Waits(const SoundComponent& s) { return s.plays == SoundPlays::WhenAsked; }       // (not the breathing beside the footsteps)

        template<typename T>
        Entity FirstBelow(Scene& scene, Entity entity)
        {
            if (!entity.IsValid()) return {};
            if (const T* c = entity.TryGet<T>(); c && Waits(*c)) return entity;
            for (Entity child = scene.FirstChild(entity); child.IsValid(); child = scene.NextSibling(child))
                if (const Entity found = FirstBelow<T>(scene, child); found.IsValid()) return found;
            return {};
        }

        template<typename T>
        Entity About(Scene& scene, Entity whose, const EventAction& action)
        {
            if (action.target)
            {
                Entity who = scene.FindByUuid(action.target);
                return who.IsValid() && who.Has<T>() ? who : Entity();
            }
            const Entity own = FirstBelow<T>(scene, whose);
            return own.IsValid() ? own : FirstBelow<T>(scene, AnimationSources::BodyOf(scene, whose));
        }
    }

    Entity EventActions::TargetOf(Scene& scene, Entity whose, const EventAction& action)
    {
        switch (action.does)
        {
        case EventDoes::Nothing:   break;
        case EventDoes::Particles: return About<ParticleEmitterComponent>(scene, whose, action);
        case EventDoes::Signal:    return About<AnimationStatesComponent>(scene, whose, action);
        case EventDoes::Keyframes: return About<KeyframesComponent>(scene, whose, action);
        case EventDoes::Sound:     return About<SoundComponent>(scene, whose, action);
        }
        return {};
    }

    bool EventActions::Do(Scene& scene, Entity whose, const EventAction& action, const How& how)
    {
        Entity who = TargetOf(scene, whose, action);
        if (!who.IsValid()) return false;
        const float strength = std::clamp(how.strength, 0.0f, 1.0f);
        switch (action.does)
        {
        case EventDoes::Nothing:   break;
        case EventDoes::Particles:
        {
            const int most = std::clamp(action.amount, 0, EventAction::kMostParticles);
            const int amount = std::min(static_cast<int>(std::ceil(static_cast<float>(most) * strength)), most);
            ParticleEmitterRuntime& rt = who.Runtime<ParticleEmitterComponent>();
            if (!how.place) rt.Emit(amount);
            else rt.EmitAt(amount, { how.place->at.x, how.place->at.y, how.place->at.z }, { how.place->up.x, how.place->up.y, how.place->up.z });
            break;
        }
        case EventDoes::Sound:
            who.Runtime<SoundComponent>().Ask(strength, how.place ? std::optional(how.place->at) : std::nullopt);
            break;
        case EventDoes::Signal:    return AnimationStates::Fire(who, action.signal);
        case EventDoes::Keyframes:
        {
            KeyframesRuntime& rt = who.Runtime<KeyframesComponent>();
            rt.started = rt.begun = true;                        // (written in the next frame, where every system finds them)
            rt.time = 0.0f;
            break;
        }
        }
        return true;
    }
}
