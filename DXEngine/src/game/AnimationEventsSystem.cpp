#include "dxpch.h"
#include "game/AnimationEventsSystem.h"
#include "audio/SoundComponents.h"
#include "game/AnimationSources.h"
#include "game/GameSystems.h"
#include "scene/Scene.h"
#include "scene/AnimationSystem.h"
#include "scene/animation/AnimationStates.h"
#include "scene/keyframes/Keyframes.h"
#include <algorithm>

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
        Entity About(Scene& scene, Entity animated, const AnimationEvent& e)
        {
            if (e.target)
            {
                Entity who = scene.FindByUuid(e.target);
                return who.IsValid() && who.Has<T>() ? who : Entity();
            }
            const Entity own = FirstBelow<T>(scene, animated);
            return own.IsValid() ? own : FirstBelow<T>(scene, AnimationSources::BodyOf(scene, animated));
        }

        class AnimationEventsSystem final : public IGameSystem
        {
        public:
            // (what happened before the game began is no business of it)
            void OnStart(Scene& scene) override { for (auto [id, now] : scene.Registry().view<AnimationEventsRuntime>().each()) now.happened.clear(); }

            void OnUpdate(Scene& scene, float) override
            {
                for (auto [id, events] : scene.Registry().view<AnimationEventsComponent>().each())
                    for (const AnimationHappened& h : RuntimeOf<AnimationEventsComponent>(scene.Registry(), id).happened)
                        if (h.event >= 0 && h.event < static_cast<int>(events.events.size())) AnimationEventDoing::Do(scene, scene.Wrap(id), events.events[h.event]);
            }
        };
    }

    Entity AnimationEventDoing::TargetOf(Scene& scene, Entity animated, const AnimationEvent& e)
    {
        switch (e.does)
        {
        case AnimationEventDoes::Nothing:   break;
        case AnimationEventDoes::Particles: return About<ParticleEmitterComponent>(scene, animated, e);
        case AnimationEventDoes::Signal:    return About<AnimationStatesComponent>(scene, animated, e);
        case AnimationEventDoes::Keyframes: return About<KeyframesComponent>(scene, animated, e);
        case AnimationEventDoes::Sound:     return About<SoundComponent>(scene, animated, e);
        }
        return {};
    }

    bool AnimationEventDoing::Do(Scene& scene, Entity animated, const AnimationEvent& e)
    {
        Entity who = TargetOf(scene, animated, e);
        if (!who.IsValid()) return false;
        switch (e.does)
        {
        case AnimationEventDoes::Nothing:   break;
        case AnimationEventDoes::Particles: who.Runtime<ParticleEmitterComponent>().Emit(std::clamp(e.amount, 0, AnimationEvent::kMostParticles)); break;
        case AnimationEventDoes::Sound:     who.Runtime<SoundComponent>().Ask(); break;
        case AnimationEventDoes::Signal:    return AnimationStates::Fire(who, e.signal);
        case AnimationEventDoes::Keyframes:
        {
            KeyframesRuntime& rt = who.Runtime<KeyframesComponent>();
            rt.started = rt.begun = true;                        // (written in the next frame, where every system finds them)
            rt.time = 0.0f;
            break;
        }
        }
        return true;
    }

    std::unique_ptr<IGameSystem> GameSystems::MakeAnimationEventsSystem() { return std::make_unique<AnimationEventsSystem>(); }
}
