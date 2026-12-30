#include "dxpch.h"
#include "game/GameSystems.h"
#include "physics/Triggers.h"
#include "scene/Scene.h"
#include "scene/keyframes/Keyframes.h"
#include <algorithm>

namespace DXEngine
{
    namespace
    {
        // Every KeyframesComponent: begins with the game, or when somebody comes into its Trigger, and writes its entity's values
        class KeyframesSystem final : public IGameSystem
        {
        public:
            void OnStart(Scene& scene) override
            {
                for (auto [id, keyframes] : scene.Registry().view<KeyframesComponent>().each()) keyframes.runtime = KeyframesRuntime();
            }

            void OnUpdate(Scene& scene, float dt) override
            {
                for (auto [id, k] : scene.Registry().view<KeyframesComponent>().each())
                {
                    KeyframesRuntime& rt = k.runtime;
                    if (rt.started) rt.time += (std::max)(dt, 0.0f) * (std::max)(k.speed, 0.0f);
                    else if (!rt.begun && k.playing && (!k.trigger || Triggers::Occupied(scene, k.trigger))) { rt.started = rt.begun = true; rt.time = 0.0f; }
                    else continue;
                    Keyframes::Apply(scene.Wrap(id), Keyframes::TimeAt(k, rt.time));
                    if (k.mode == KeyframesMode::Once && rt.time >= k.length) rt.started = false;       // it stays at its end
                }
            }
        };
    }

    std::unique_ptr<IGameSystem> GameSystems::MakeKeyframesSystem() { return std::make_unique<KeyframesSystem>(); }
}
