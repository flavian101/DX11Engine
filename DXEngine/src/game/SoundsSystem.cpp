#include "dxpch.h"
#include "audio/SoundComponents.h"
#include "game/GameSystems.h"
#include "game/SoundHost.h"
#include "physics/ScenePhysics.h"
#include "scene/Scene.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        // What stands between a Sound that heeds walls and who listens (SoundHost plays them).
        class SoundsSystem final : public IGameSystem
        {
        public:
            explicit SoundsSystem(std::shared_ptr<ScenePhysics> physics) : m_Physics(std::move(physics)) {}

            void OnStart(Scene& scene) override { ForgetRuntime<SoundComponent>(scene.Registry()); }

            void OnUpdate(Scene& scene, float seconds) override
            {
                const SoundEar* ear = scene.Registry().ctx().find<SoundEar>();
                if (!ear || !m_Physics || !m_Physics->Running()) return;
                ++m_Frame;
                uint32_t n = 0;
                for (auto [id, s] : scene.Registry().view<SoundComponent>().each())
                {
                    if (!s.walls || !s.inWorld) continue;
                    SoundRuntime& rt = RuntimeOf<SoundComponent>(scene.Registry(), id);
                    if ((n++ + m_Frame) % 6 == 0)                       // each a few times a second
                    {
                        DirectX::XMFLOAT3 at;
                        DirectX::XMStoreFloat3(&at, TransformSystem::WorldNow(scene, scene.Wrap(id)).r[3]);
                        const DirectX::XMFLOAT3 way{ at.x - ear->at.x, at.y - ear->at.y, at.z - ear->at.z };
                        const float distance = std::sqrt(way.x * way.x + way.y * way.y + way.z * way.z);
                        PhysicsHit hit;
                        // (what it sits on or in is not in its way: the last half metre. Nor is anybody who stands between)
                        rt.blocked = distance > 0.5f && distance < s.farthest * 1.05f
                            && m_Physics->Raycast(ear->at, { way.x / distance, way.y / distance, way.z / distance }, distance - 0.5f, hit, m_Physics->Layers().MetBy(PhysicsLayers::kCamera).WithoutCharacters());
                    }
                    rt.behind += ((rt.blocked ? 1.0f : 0.0f) - rt.behind) * (1.0f - std::exp(-std::max(seconds, 0.0f) * 8.0f));
                }
            }

        private:
            std::shared_ptr<ScenePhysics> m_Physics;
            uint32_t m_Frame = 0;
        };
    }

    std::unique_ptr<IGameSystem> GameSystems::MakeSoundsSystem(std::shared_ptr<ScenePhysics> physics) { return std::make_unique<SoundsSystem>(std::move(physics)); }
}
