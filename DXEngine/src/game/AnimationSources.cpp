#include "dxpch.h"
#include "AnimationSources.h"
#include "game/GameSystems.h"
#include "input/InputActions.h"
#include "physics/TriggerComponent.h"
#include "scene/Scene.h"
#include "scene/TransformSystem.h"
#include "scene/AnimationSystem.h"
#include "scene/animation/AnimationStates.h"
#include <cmath>
#include <unordered_map>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kFastest = 100.0f;           // metres a second: faster is no walk, somebody was put somewhere else

        class AnimationSourcesSystem final : public IGameSystem
        {
        public:
            explicit AnimationSourcesSystem(PlayerInputSource input) : m_Input(std::move(input)) {}

            void OnStart(Scene& scene) override
            {
                m_Were.clear();
                for (auto [id, states] : scene.Registry().view<AnimationStatesComponent>().each()) AnimationStates::Restart(scene.Wrap(id));
            }
            void OnStop(Scene&) override { m_Were.clear(); }

            void OnUpdate(Scene& scene, float dt) override
            {
                std::unordered_map<entt::entity, Was> are;
                const PlayerInput input = m_Input ? m_Input() : PlayerInput{};
                for (auto [id, states] : scene.Registry().view<AnimationStatesComponent>().each())
                {
                    bool any = false;
                    for (const AnimationValue& v : states.values) any |= v.source != AnimationSource::Game;
                    if (!any) continue;
                    const Entity body = AnimationSources::BodyOf(scene, scene.Wrap(id));
                    auto found = are.find(body.Id());
                    if (found == are.end()) found = are.emplace(body.Id(), Now(scene, body, dt)).first;     // (several may be carried by one)
                    const CharacterControllerComponent* c = scene.Registry().try_get<CharacterControllerComponent>(body.Id());
                    const Keyed keyed{ InputActions::Of(scene, scene.Wrap(id)), c && c->driver != CharacterDriver::Player ? PlayerInput{} : input, dt > 0.0f };
                    Write(scene, scene.Wrap(id), states, found->second.going, keyed);
                }
                m_Were = std::move(are);                 // who is gone is forgotten
            }

        private:
            struct Was { XMFLOAT3 at{}; AnimationSources::Going going; };
            struct Keyed { const InputActionsComponent* own; PlayerInput input; bool going; };       // (not going: the game is paused, and a key does nothing)

            Was Now(Scene& scene, Entity body, float dt) const
            {
                const auto before = m_Were.find(body.Id());
                const bool knew = before != m_Were.end();
                Was now;
                const XMMATRIX world = TransformSystem::WorldNow(scene, body);
                XMStoreFloat3(&now.at, world.r[3]);
                if (!(dt > 0.0f)) { if (knew) now = before->second; now.going.jumped = false; return now; }

                AnimationSources::Going& g = now.going;
                XMFLOAT3 v{ 0.0f, 0.0f, 0.0f };
                if (body.Has<CharacterControllerComponent>())
                {
                    const CharacterRuntime& c = body.Runtime<CharacterControllerComponent>();
                    v = c.velocity;
                    // Carried by its animation: what counts is where it means to go. The speed chooses the animation; if that made the speed, somebody
                    // who stands would never begin to walk, and somebody who stops would never quite stand.
                    if (c.carried.weight > 0.0f) { v.x = c.going.x; v.z = c.going.y; }
                    g.up = c.verticalSpeed;
                    g.onGround = c.grounded;
                    const bool stood = !knew || before->second.going.onGround;
                    g.jumped = knew && stood && !g.onGround && g.up > 0.0f;
                    g.secondsInAir = g.onGround ? 0.0f : (knew ? before->second.going.secondsInAir : 0.0f) + dt;
                }
                else if (knew)
                {
                    v = { (now.at.x - before->second.at.x) / dt, (now.at.y - before->second.at.y) / dt, (now.at.z - before->second.at.z) / dt };
                    if (std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z) > kFastest) v = {};
                    g.up = v.y;
                }
                g.speed = std::sqrt(v.x * v.x + v.z * v.z);
                // which way it looks, seen from above
                const float fx = XMVectorGetX(world.r[2]), fz = XMVectorGetZ(world.r[2]), length = std::sqrt(fx * fx + fz * fz);
                if (length > 1e-6f)
                {
                    g.forward = (v.x * fx + v.z * fz) / length;
                    g.sideways = (v.x * fz - v.z * fx) / length;
                }
                return now;
            }

            static void Write(Scene& scene, Entity who, const AnimationStatesComponent& states, const AnimationSources::Going& g, const Keyed& keyed)
            {
                for (const AnimationValue& v : states.values)
                {
                    switch (v.source)
                    {
                    case AnimationSource::Game:          break;
                    case AnimationSource::Speed:         AnimationStates::SetNumber(who, v.name, g.speed); break;
                    case AnimationSource::ForwardSpeed:  AnimationStates::SetNumber(who, v.name, g.forward); break;
                    case AnimationSource::SidewaysSpeed: AnimationStates::SetNumber(who, v.name, g.sideways); break;
                    case AnimationSource::UpSpeed:       AnimationStates::SetNumber(who, v.name, g.up); break;
                    case AnimationSource::SecondsInAir:  AnimationStates::SetNumber(who, v.name, g.secondsInAir); break;
                    case AnimationSource::OnGround:      AnimationStates::SetYesNo(who, v.name, g.onGround); break;
                    case AnimationSource::Jumped:        if (g.jumped) AnimationStates::Fire(who, v.name); break;
                    case AnimationSource::Key:
                        if (!keyed.going) break;
                        if (v.kind == AnimationValueKind::YesNo) AnimationStates::SetYesNo(who, v.name, InputActions::Held(keyed.own, v.action, keyed.input));
                        else if (InputActions::Pressed(keyed.own, v.action, keyed.input)) AnimationStates::Fire(who, v.name);
                        break;
                    case AnimationSource::InTrigger:
                    {
                        const Entity e = v.trigger ? scene.FindByUuid(v.trigger) : Entity();
                        const TriggerRuntime* t = e.IsValid() && e.Has<TriggerComponent>() ? &e.Runtime<TriggerComponent>() : nullptr;
                        if (v.kind == AnimationValueKind::YesNo) AnimationStates::SetYesNo(who, v.name, t && !t->inside.empty());
                        else if (t && !t->entered.empty()) AnimationStates::Fire(who, v.name);
                        break;
                    }
                    }
                }
            }

            PlayerInputSource m_Input;
            std::unordered_map<entt::entity, Was> m_Were;        // the bodies, a frame ago
        };
    }

    Entity AnimationSources::BodyOf(Scene& scene, Entity animated)
    {
        for (Entity e = animated; e.IsValid(); e = scene.GetParent(e))
            if (e.Has<CharacterControllerComponent>()) return e;
        return animated;
    }

    std::unique_ptr<IGameSystem> GameSystems::MakeAnimationSourcesSystem(PlayerInputSource input) { return std::make_unique<AnimationSourcesSystem>(std::move(input)); }
}
