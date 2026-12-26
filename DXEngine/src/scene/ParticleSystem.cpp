#include "dxpch.h"
#include "ParticleSystem.h"
#include "Scene.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        void Step(ParticleEmitterComponent& c, const Particles::Float3& position, const Particles::Float3& right, const Particles::Float3& up, const DirectX::XMFLOAT3& wind, float deltaSeconds)
        {
            using Particles::Emitter;

            if (!c.runtime.emitter)
            {
                c.runtime.emitter = std::make_shared<Emitter>(c.settings);
                c.settingsChanged = false;
                c.restartRequested = false;
            }
            else if (c.restartRequested)
            {
                c.runtime.emitter->SetSettings(c.settings);
                c.runtime.emitter->Reset();                      // clock at 0, generator re-seeded (this is where a new seed applies)
                c.settingsChanged = false;
                c.restartRequested = false;
            }
            else if (c.settingsChanged)
            {
                c.runtime.emitter->SetSettings(c.settings);
                c.settingsChanged = false;
            }

            c.runtime.emitter->SetOrigin(position);
            c.runtime.emitter->SetOrientation(right, up);
            c.runtime.emitter->SetWind({ wind.x, wind.y, wind.z });

            const int more = std::exchange(c.emitRequested, 0);
            if (!c.playing) return;
            c.runtime.emitter->Emit(more);                       // (after the origin: they are born where the entity is now)
            const float scale = std::isfinite(c.timeScale) ? std::clamp(c.timeScale, 0.0f, ParticleEmitterComponent::kTimeScaleMax) : 1.0f;
            const float dt = std::isfinite(deltaSeconds) ? std::clamp(deltaSeconds, 0.0f, ParticleSystem::kMaxFrameSeconds) : 0.0f;
            if (dt * scale > 0.0f)
                c.runtime.emitter->Update(dt * scale);
        }
    }

    void ParticleSystem::UpdateEmitterWorld(ParticleEmitterComponent& c, const DirectX::XMFLOAT4X4& world, float deltaSeconds, const DirectX::XMFLOAT3& wind)
    {
        Step(c, { world._41, world._42, world._43 }, { world._11, world._12, world._13 }, { world._21, world._22, world._23 }, wind, deltaSeconds);
    }

    void ParticleSystem::UpdateEmitter(ParticleEmitterComponent& c, const DirectX::XMFLOAT3& worldPosition, float deltaSeconds, const DirectX::XMFLOAT3& wind)
    {
        Step(c, { worldPosition.x, worldPosition.y, worldPosition.z }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, wind, deltaSeconds);
    }

    void ParticleSystem::Update(Scene& scene, float deltaSeconds)
    {
        const DirectX::XMFLOAT3 wind = scene.GetEnvironment().WindVelocity();
        auto view = scene.Registry().view<TransformComponent, ParticleEmitterComponent>();
        for (auto [entity, transform, emitter] : view.each())
            UpdateEmitterWorld(emitter, transform.world, deltaSeconds, wind);
    }

    std::size_t ParticleSystem::AliveCount(const ParticleEmitterComponent& c)
    {
        return c.runtime.emitter ? c.runtime.emitter->Count() : 0;
    }

    std::uint64_t ParticleSystem::DroppedCount(const ParticleEmitterComponent& c)
    {
        return c.runtime.emitter ? c.runtime.emitter->Dropped() : 0;
    }
}
