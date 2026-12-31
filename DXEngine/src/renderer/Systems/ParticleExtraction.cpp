#include "dxpch.h"
#include "ParticleExtraction.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    Particles::Float3 ParticleExtraction::CameraForward(const DirectX::XMFLOAT4X4& view)
    {
        // position * View = a point in view space, so the world direction of view-space +Z (the way a left-handed camera looks) is the
        // THIRD COLUMN of View.
        const float x = view._13, y = view._23, z = view._33;
        const float length = std::sqrt(x * x + y * y + z * z);
        if (!(length > 1e-6f)) return { 0.0f, 0.0f, 1.0f };
        return { x / length, y / length, z / length };
    }

    void ParticleExtraction::Extract(Scene& scene, const ExtractionCamera& camera, ParticleBatch& out, RenderStatistics& stats, const HiddenSet* hidden)
    {
        using namespace DirectX;
        out.Clear();

        Particles::CameraView view;
        view.position = { camera.position.x, camera.position.y, camera.position.z };
        view.forward = CameraForward(camera.view);
        const ViewVolume frustum = SceneExtraction::BuildFrustum(camera);

        for (const entt::entity entity : scene.Registry().view<ParticleEmitterComponent>())
        {
            if (hidden && hidden->count(static_cast<uint32_t>(entity))) continue;   // left out of this view
            const Particles::Emitter* emitter = RuntimeOf<ParticleEmitterComponent>(std::as_const(scene.Registry()), entity).emitter.get();
            if (!emitter || emitter->Count() == 0) continue;

            const Particles::PackResult packed = m_Packer.Pack(*emitter, view);
            if (packed.count == 0) continue;

            const XMFLOAT3 lo(packed.boundsMin.x, packed.boundsMin.y, packed.boundsMin.z);
            const XMFLOAT3 hi(packed.boundsMax.x, packed.boundsMax.y, packed.boundsMax.z);
            const XMFLOAT3 center((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f);
            const BoundingBox box(center, XMFLOAT3((hi.x - lo.x) * 0.5f, (hi.y - lo.y) * 0.5f, (hi.z - lo.z) * 0.5f));
            if (frustum.Contains(box) == DISJOINT) continue;          // the whole effect is outside the view

            const uint32_t room = kMaxParticleInstances - static_cast<uint32_t>(out.instances.size());
            const uint32_t count = static_cast<uint32_t>(std::min<std::size_t>(packed.count, room));
            if (count < packed.count) stats.particlesDropped += static_cast<uint32_t>(packed.count) - count;
            if (count == 0) continue;

            ParticleDraw draw;
            draw.render = &emitter->Settings().render;
            draw.firstInstance = static_cast<uint32_t>(out.instances.size());
            draw.instanceCount = count;
            const float dx = center.x - camera.position.x, dy = center.y - camera.position.y, dz = center.z - camera.position.z;
            draw.distance = std::sqrt(dx * dx + dy * dy + dz * dz);

            const std::vector<Particles::ParticleInstance>& instances = m_Packer.Instances();
            out.instances.insert(out.instances.end(), instances.begin(), instances.begin() + count);

            // their ribbons first, so that a spark is drawn over its own
            if (const uint32_t points = m_Packer.TrailPoints(); points && out.instances.size() < kMaxParticleInstances)
            {
                ParticleDraw trails = draw;
                trails.trailPoints = points;
                trails.firstInstance = static_cast<uint32_t>(out.instances.size());
                trails.instanceCount = std::min(count, (kMaxParticleInstances - trails.firstInstance) / points);
                const std::vector<Particles::ParticleInstance>& places = m_Packer.Trails();
                out.instances.insert(out.instances.end(), places.begin(), places.begin() + static_cast<size_t>(trails.instanceCount) * points);
                if (trails.instanceCount) out.draws.push_back(trails);
            }
            out.draws.push_back(draw);

            ++stats.particleEmitters;
            stats.particlesDrawn += count;
        }

        // Far effect first. stable_sort: equal distances keep the registry's order, so a still scene is drawn the same way every frame.
        std::stable_sort(out.draws.begin(), out.draws.end(), [](const ParticleDraw& a, const ParticleDraw& b) { return a.distance > b.distance; });
    }
}
