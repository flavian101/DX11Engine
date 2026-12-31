#include "dxpch.h"
#include "game/AnimationSources.h"
#include "game/GameSystems.h"
#include "scene/Scene.h"
#include "scene/TransformSystem.h"
#include "scene/animation/RootMotion.h"
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        // Takes what the animations did in the frame before (RootMotionRuntime) to who they belong to: a character is told how far it is
        // carried and goes there itself, by its own rules (StepCharacter); anything else is moved here.
        class RootMotionSystem final : public IGameSystem
        {
        public:
            // (what was played before the game began moves nobody)
            void OnStart(Scene& scene) override { for (auto [id, root] : scene.Registry().view<RootMotionRuntime>().each()) root.step = {}; }

            void OnUpdate(Scene& scene, float) override
            {
                for (auto [id, c] : scene.Registry().view<CharacterRuntime>().each()) c.carried = {};
                for (auto [id, root, transform] : scene.Registry().view<RootMotionComponent, TransformComponent>().each())
                {
                    const RootMotionStep step = std::exchange(RuntimeOf<RootMotionComponent>(scene.Registry(), id).step, {});
                    if (!(step.weight > 0.0f)) continue;
                    Entity animated = scene.Wrap(id), body = AnimationSources::BodyOf(scene, animated);
                    if (body.Has<CharacterControllerComponent>())
                    {
                        CharacterRuntime& c = body.Runtime<CharacterControllerComponent>();
                        if (step.weight < c.carried.weight) continue;       // (a rider and a horse: the one that is seen to go more)
                        const XMMATRIX world = TransformSystem::WorldNow(scene, animated);
                        XMFLOAT3 move;
                        XMStoreFloat3(&move, XMVector3TransformNormal(XMLoadFloat3(&step.move), world));
                        const bool mirrored = XMVectorGetX(XMMatrixDeterminant(world)) < 0.0f;
                        c.carried = { { move.x, move.z }, mirrored ? -step.turn : step.turn, step.weight };
                        continue;
                    }
                    XMStoreFloat3(&transform.position, XMVector3Transform(XMLoadFloat3(&step.move), transform.Local()));
                    if (step.turn != 0.0f)
                        XMStoreFloat4(&transform.rotation, XMQuaternionNormalize(XMQuaternionMultiply(XMQuaternionRotationAxis(XMLoadFloat3(&step.up), step.turn), XMLoadFloat4(&transform.rotation))));
                }
            }
        };
    }

    std::unique_ptr<IGameSystem> GameSystems::MakeRootMotionSystem() { return std::make_unique<RootMotionSystem>(); }
}
