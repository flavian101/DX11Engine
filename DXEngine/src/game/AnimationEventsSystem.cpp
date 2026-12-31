#include "dxpch.h"
#include "game/EventActions.h"
#include "game/GameSystems.h"
#include "scene/AnimationSystem.h"
#include "scene/animation/AnimationEvents.h"

namespace DXEngine
{
    namespace
    {
        class AnimationEventsSystem final : public IGameSystem
        {
        public:
            // (what happened before the game began is no business of it)
            void OnStart(Scene& scene) override { for (auto [id, now] : scene.Registry().view<AnimationEventsRuntime>().each()) now.happened.clear(); }

            void OnUpdate(Scene& scene, float) override
            {
                for (auto [id, events] : scene.Registry().view<AnimationEventsComponent>().each())
                    for (const AnimationHappened& h : RuntimeOf<AnimationEventsComponent>(scene.Registry(), id).happened)
                        if (h.event >= 0 && h.event < static_cast<int>(events.events.size())) EventActions::Do(scene, scene.Wrap(id), events.events[h.event]);
            }
        };
    }

    std::unique_ptr<IGameSystem> GameSystems::MakeAnimationEventsSystem() { return std::make_unique<AnimationEventsSystem>(); }
}
