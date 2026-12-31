#include "dxpch.h"
#include "ParticleSystem.h"
#include "Scene.h"
#include "terrain/TerrainQuery.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        void Step(const ParticleEmitterComponent& c, ParticleEmitterRuntime& rt, const Particles::Float3& position, const Particles::Float3& right, const Particles::Float3& up, const DirectX::XMFLOAT3& wind, float deltaSeconds)
        {
            using Particles::Emitter;

            if (!rt.emitter)
            {
                rt.emitter = std::make_shared<Emitter>(c.settings);
                rt.settingsChanged = false;
                rt.restartRequested = false;
            }
            else if (rt.restartRequested)
            {
                rt.emitter->SetSettings(c.settings);
                rt.emitter->Reset();                      // clock at 0, generator re-seeded (this is where a new seed applies)
                rt.settingsChanged = false;
                rt.restartRequested = false;
            }
            else if (rt.settingsChanged)
            {
                rt.emitter->SetSettings(c.settings);
                rt.settingsChanged = false;
            }

            rt.emitter->SetOrigin(position);
            rt.emitter->SetOrientation(right, up);
            rt.emitter->SetWind({ wind.x, wind.y, wind.z });
            rt.emitter->Hold(rt.held);

            const int more = std::exchange(rt.emitRequested, 0);
            const std::vector<ParticleEmitterRuntime::Elsewhere> elsewhere = std::exchange(rt.emitElsewhere, {});
            if (!c.playing) return;
            for (const auto& [count, at, axis] : elsewhere)
            {
                rt.emitter->SetOrigin(at);
                rt.emitter->SetOrientation({ 1.0f, 0.0f, 0.0f }, axis);
                rt.emitter->Emit(count);
            }
            if (!elsewhere.empty())
            {
                rt.emitter->SetOrigin(position);
                rt.emitter->SetOrientation(right, up);
            }
            rt.emitter->Emit(more);                       // (after the origin: they are born where the entity is now)
            const float scale = std::isfinite(c.timeScale) ? std::clamp(c.timeScale, 0.0f, ParticleEmitterComponent::kTimeScaleMax) : 1.0f;
            const float dt = std::isfinite(deltaSeconds) ? std::clamp(deltaSeconds, 0.0f, ParticleSystem::kMaxFrameSeconds) : 0.0f;
            if (dt * scale > 0.0f)
                rt.emitter->Update(dt * scale);
        }
    }

    namespace
    {
        // The terrains as something to bounce off
        Particles::SolidQuery GroundOf(Scene& scene)
        {
            return [&scene](const Particles::Float3& from, const Particles::Float3& to, Particles::SolidPlane& hit)
            {
                float a = 0.0f, b = 0.0f;
                if (!TerrainQuery::HeightAt(scene, from.x, from.z, a) || !TerrainQuery::HeightAt(scene, to.x, to.z, b)) return false;
                const float above = from.y - a, under = b - to.y;
                if (under <= 0.0f || above < -0.5f) return false;              // it stays above it; or it is in a cellar
                const float t = std::clamp(above / std::max(above + under, 1e-6f), 0.0f, 1.0f);
                hit.point = { from.x + (to.x - from.x) * t, 0.0f, from.z + (to.z - from.z) * t };
                constexpr float kStep = 0.25f;
                float x = 0.0f, z = 0.0f;
                TerrainQuery::HeightAt(scene, hit.point.x, hit.point.z, hit.point.y);
                if (!TerrainQuery::HeightAt(scene, hit.point.x + kStep, hit.point.z, x)) x = hit.point.y;
                if (!TerrainQuery::HeightAt(scene, hit.point.x, hit.point.z + kStep, z)) z = hit.point.y;
                const float nx = hit.point.y - x, nz = hit.point.y - z, length = std::sqrt(nx * nx + kStep * kStep + nz * nz);
                hit.normal = { nx / length, kStep / length, nz / length };
                return true;
            };
        }
    }

    void ParticleSystem::UpdateEmitterWorld(const ParticleEmitterComponent& c, ParticleEmitterRuntime& rt, const DirectX::XMFLOAT4X4& world, float deltaSeconds, const DirectX::XMFLOAT3& wind)
    {
        Step(c, rt, { world._41, world._42, world._43 }, { world._11, world._12, world._13 }, { world._21, world._22, world._23 }, wind, deltaSeconds);
    }

    void ParticleSystem::UpdateEmitter(const ParticleEmitterComponent& c, ParticleEmitterRuntime& rt, const DirectX::XMFLOAT3& worldPosition, float deltaSeconds, const DirectX::XMFLOAT3& wind)
    {
        Step(c, rt, { worldPosition.x, worldPosition.y, worldPosition.z }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, wind, deltaSeconds);
    }

    void ParticleSystem::Update(Scene& scene, float deltaSeconds)
    {
        const DirectX::XMFLOAT3 wind = scene.GetEnvironment().WindVelocity();
        auto view = scene.Registry().view<TransformComponent, ParticleEmitterComponent>();
        for (auto [entity, transform, emitter] : view.each())
        {
            ParticleEmitterRuntime& rt = RuntimeOf<ParticleEmitterComponent>(scene.Registry(), entity);
            if (rt.emitter)
            {
                if (!emitter.settings.ground.on)  rt.emitter->SetSolid(nullptr);
                else if (rt.solid)   rt.emitter->SetSolid(rt.solid);
                else                              rt.emitter->SetSolid(GroundOf(scene));      // the editor's view: nothing is solid there but the ground
            }
            UpdateEmitterWorld(emitter, rt, transform.world, deltaSeconds, wind);
        }
    }

    std::size_t ParticleSystem::AliveCount(const ParticleEmitterRuntime& rt)
    {
        return rt.emitter ? rt.emitter->Count() : 0;
    }

    std::uint64_t ParticleSystem::DroppedCount(const ParticleEmitterRuntime& rt)
    {
        return rt.emitter ? rt.emitter->Dropped() : 0;
    }
}
