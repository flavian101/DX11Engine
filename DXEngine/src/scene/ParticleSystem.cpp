#include "dxpch.h"
#include "ParticleSystem.h"
#include "Scene.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    void ParticleSystem::UpdateEmitter(ParticleEmitterComponent& c, const DirectX::XMFLOAT3& worldPosition, float deltaSeconds)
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

        c.runtime.emitter->SetOrigin({ worldPosition.x, worldPosition.y, worldPosition.z });

        if (!c.playing) return;
        const float scale = std::isfinite(c.timeScale) ? std::clamp(c.timeScale, 0.0f, ParticleEmitterComponent::kTimeScaleMax) : 1.0f;
        const float dt = std::isfinite(deltaSeconds) ? std::clamp(deltaSeconds, 0.0f, kMaxFrameSeconds) : 0.0f;
        if (dt * scale > 0.0f)
            c.runtime.emitter->Update(dt * scale);
    }

    void ParticleSystem::Update(Scene& scene, float deltaSeconds)
    {
        auto view = scene.Registry().view<TransformComponent, ParticleEmitterComponent>();
        for (auto [entity, transform, emitter] : view.each())
            UpdateEmitter(emitter, transform.WorldPosition(), deltaSeconds);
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
