#include "dxpch.h"
#include "game/GameSystems.h"
#include "physics/Triggers.h"
#include "physics/ScenePhysics.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include <cmath>

namespace DXEngine
{
    namespace
    {
        // Every ParticleEmitterComponent, before ParticleSystem moves it on: one with a Trigger is held until somebody is in there, and what
        // bounces is told what is solid.
        class ParticlesSystem final : public IGameSystem
        {
        public:
            explicit ParticlesSystem(std::shared_ptr<ScenePhysics> physics) : m_Physics(std::move(physics)) {}

            void OnStart(Scene& scene) override
            {
                for (auto [id, p] : scene.Registry().view<ParticleEmitterComponent>().each())
                {
                    ParticleEmitterRuntime& rt = RuntimeOf<ParticleEmitterComponent>(scene.Registry(), id);
                    rt.begun = false;
                    rt.held = static_cast<bool>(p.trigger);
                    if (p.trigger) rt.Restart();                      // (what the editor showed of it is gone)
                }
            }

            void OnUpdate(Scene& scene, float) override
            {
                for (auto [id, p] : scene.Registry().view<ParticleEmitterComponent>().each())
                {
                    ParticleEmitterRuntime& rt = RuntimeOf<ParticleEmitterComponent>(scene.Registry(), id);
                    if (p.trigger)
                    {
                        const bool there = Triggers::Occupied(scene, p.trigger);
                        rt.begun |= there;
                        rt.held = !(there || (p.goesOn && rt.begun));
                    }
                    else rt.held = false;
                    if (p.settings.ground.on && !rt.solid && m_Physics && m_Physics->Running()) rt.solid = Solid(m_Physics);
                }
            }

            void OnStop(Scene& scene) override
            {
                for (auto [id, rt] : scene.Registry().view<ParticleEmitterRuntime>().each()) { rt.held = rt.begun = false; rt.solid = nullptr; }
            }

        private:
            static Particles::SolidQuery Solid(const std::shared_ptr<ScenePhysics>& physics)
            {
                return [weak = std::weak_ptr<ScenePhysics>(physics)](const Particles::Float3& from, const Particles::Float3& to, Particles::SolidPlane& hit)
                {
                    const std::shared_ptr<ScenePhysics> world = weak.lock();
                    if (!world) return false;
                    const DirectX::XMFLOAT3 way{ to.x - from.x, to.y - from.y, to.z - from.z };
                    const float length = std::sqrt(way.x * way.x + way.y * way.y + way.z * way.z);
                    PhysicsHit h;                                    // (sparks from somebody start inside them: nobody is in the way of particles)
                    if (!(length > 0.0f) || !world->Raycast({ from.x, from.y, from.z }, { way.x / length, way.y / length, way.z / length }, length, h, world->Layers().MetBy(PhysicsLayers::kThings).WithoutCharacters())) return false;
                    hit.point = { h.point.x, h.point.y, h.point.z };
                    hit.normal = { h.normal.x, h.normal.y, h.normal.z };
                    return true;
                };
            }

            std::shared_ptr<ScenePhysics> m_Physics;
        };
    }

    std::unique_ptr<IGameSystem> GameSystems::MakeParticlesSystem(std::shared_ptr<ScenePhysics> physics) { return std::make_unique<ParticlesSystem>(std::move(physics)); }
}
