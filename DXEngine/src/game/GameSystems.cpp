#include "dxpch.h"
#include "GameSystems.h"
#include "scene/Scene.h"
#include "scene/terrain/TerrainQuery.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace GameSystems
    {
        using namespace DirectX;

        namespace
        {
            constexpr float kGroundSnap = 0.5f;          // metres: walking down a slope keeps the feet on it instead of hopping

            class MoverSystem final : public IGameSystem
            {
            public:
                void OnUpdate(Scene& scene, float dt) override
                {
                    auto view = scene.Registry().view<MoverComponent, TransformComponent>();
                    for (const entt::entity id : view)
                    {
                        MoverComponent& m = view.get<MoverComponent>(id);
                        TransformComponent& t = view.get<TransformComponent>(id);
                        MoverRuntime& rt = m.runtime;
                        if (!rt.started) { rt.started = true; rt.origin = t.position; rt.time = 0.0f; }
                        rt.time += (std::max)(dt, 0.0f);

                        float f = 1.0f;
                        if (m.duration > 1e-4f)
                        {
                            const float legs = rt.time / m.duration;
                            if (m.pingPong)
                            {
                                const float phase = std::fmod(legs, 2.0f);
                                f = phase <= 1.0f ? phase : 2.0f - phase;
                            }
                            else
                                f = (std::min)(legs, 1.0f);
                        }
                        if (m.smooth) f = f * f * (3.0f - 2.0f * f);
                        t.position = { rt.origin.x + m.offset.x * f, rt.origin.y + m.offset.y * f, rt.origin.z + m.offset.z * f };
                    }
                }
            };

            class RotatorSystem final : public IGameSystem
            {
            public:
                void OnUpdate(Scene& scene, float dt) override
                {
                    auto view = scene.Registry().view<RotatorComponent, TransformComponent>();
                    for (const entt::entity id : view)
                    {
                        const RotatorComponent& r = view.get<RotatorComponent>(id);
                        TransformComponent& t = view.get<TransformComponent>(id);
                        const XMVECTOR axis = XMLoadFloat3(&r.axis);
                        if (XMVectorGetX(XMVector3LengthSq(axis)) < 1e-8f) continue;     // no axis: nothing to turn about
                        const XMVECTOR turn = XMQuaternionRotationNormal(XMVector3Normalize(axis), XMConvertToRadians(r.degreesPerSecond * dt));
                        const XMVECTOR q = XMLoadFloat4(&t.rotation);
                        // XMQuaternionMultiply(a, b) = a, then b: about the entity's own axis the turn comes first
                        const XMVECTOR result = r.localAxis ? XMQuaternionMultiply(turn, q) : XMQuaternionMultiply(q, turn);
                        XMStoreFloat4(&t.rotation, XMQuaternionNormalize(result));
                    }
                }
            };

            class CharacterControllerSystem final : public IGameSystem
            {
            public:
                explicit CharacterControllerSystem(PlayerInputSource input) : m_Input(std::move(input)) {}

                void OnUpdate(Scene& scene, float dt) override
                {
                    const PlayerInput in = m_Input ? m_Input() : PlayerInput{};
                    std::vector<entt::entity> characters;
                    for (const entt::entity id : scene.Registry().view<CharacterControllerComponent, TransformComponent>()) characters.push_back(id);
                    for (const entt::entity id : characters) StepCharacter(scene, scene.Wrap(id), in, dt);
                }

            private:
                PlayerInputSource m_Input;
            };

            // the yaw of a rotation: the angle about +Y of its +Z axis laid flat
            float YawOf(const XMFLOAT4& rotation)
            {
                XMFLOAT3 f;
                XMStoreFloat3(&f, XMVector3Rotate(XMVectorSet(0, 0, 1, 0), XMLoadFloat4(&rotation)));
                return (f.x * f.x + f.z * f.z) > 1e-10f ? std::atan2(f.x, f.z) : 0.0f;
            }
        }

        Entity CharacterCamera(Scene& scene, Entity character)
        {
            for (Entity child = scene.FirstChild(character); child.IsValid(); child = scene.NextSibling(child))
                if (child.Has<CameraComponent>() && child.Has<TransformComponent>()) return child;
            return Entity();
        }

        void StepCharacter(Scene& scene, Entity character, const PlayerInput& in, float dt)
        {
            CharacterControllerComponent* c = character.TryGet<CharacterControllerComponent>();
            TransformComponent* t = character.TryGet<TransformComponent>();
            if (!c || !t) return;
            dt = std::clamp(dt, 0.0f, 0.1f);            // a long hitch (loading, a breakpoint) must not throw the character through the ground
            CharacterRuntime& rt = c->runtime;
            Entity eyes = CharacterCamera(scene, character);

            if (!rt.started)
            {
                rt.started = true;
                rt.yaw = YawOf(t->rotation);
                rt.pitch = 0.0f;
                if (eyes.IsValid())
                {
                    // the camera's own tilt is where the look starts (its +Z axis seen from the side)
                    XMFLOAT3 f;
                    XMStoreFloat3(&f, XMVector3Rotate(XMVectorSet(0, 0, 1, 0), XMLoadFloat4(&eyes.Get<TransformComponent>().rotation)));
                    rt.pitch = std::atan2(-f.y, std::sqrt(f.x * f.x + f.z * f.z));
                }
                rt.verticalSpeed = 0.0f;
                rt.startHeight = t->position.y;
                rt.grounded = false;
            }

            // ---- look: the body turns, the eyes tilt (mouse down = look down = +X rotation of a +Z forward)
            const float sensitivity = XMConvertToRadians((std::max)(c->lookSensitivity, 0.0f));
            const float maxPitch = XMConvertToRadians(std::clamp(c->maxPitch, 0.0f, 89.9f));
            rt.yaw = std::remainder(rt.yaw + in.lookX * sensitivity, XM_2PI);
            rt.pitch = std::clamp(rt.pitch + in.lookY * sensitivity, -maxPitch, maxPitch);
            XMStoreFloat4(&t->rotation, XMQuaternionRotationRollPitchYaw(0.0f, rt.yaw, 0.0f));
            if (eyes.IsValid())
                XMStoreFloat4(&eyes.Get<TransformComponent>().rotation, XMQuaternionRotationRollPitchYaw(rt.pitch, 0.0f, 0.0f));

            // ---- walk: along the ground, in the direction the body faces
            float mx = std::clamp(in.moveX, -1.0f, 1.0f), mz = std::clamp(in.moveZ, -1.0f, 1.0f);
            const float amount = std::sqrt(mx * mx + mz * mz);
            if (amount > 1.0f) { mx /= amount; mz /= amount; }          // diagonals are not faster
            const float speed = (in.run ? c->runSpeed : c->walkSpeed) * dt;
            const float s = std::sin(rt.yaw), co = std::cos(rt.yaw);
            // forward = (sin yaw, 0, cos yaw); right = up x forward = (cos yaw, 0, -sin yaw)
            t->position.x += (s * mz + co * mx) * speed;
            t->position.z += (co * mz - s * mx) * speed;

            // ---- fall and jump
            float ground = rt.startHeight;
            TerrainQuery::HeightAt(scene, t->position.x, t->position.z, ground);    // (no terrain here: the floor it started on)
            const bool wasGrounded = rt.grounded;
            bool jumped = false;
            if (rt.grounded && in.jump) { rt.verticalSpeed = (std::max)(c->jumpSpeed, 0.0f); rt.grounded = false; jumped = true; }
            rt.verticalSpeed -= (std::max)(c->gravity, 0.0f) * dt;
            t->position.y += rt.verticalSpeed * dt;

            if (t->position.y <= ground)
            {
                t->position.y = ground;                 // landed (or walked into a rise): stand on it
                rt.verticalSpeed = 0.0f;
                rt.grounded = true;
            }
            else if (wasGrounded && !jumped && t->position.y - ground <= kGroundSnap)
            {
                t->position.y = ground;                 // walking downhill: stay on the slope
                rt.verticalSpeed = 0.0f;
                rt.grounded = true;
            }
            else
                rt.grounded = false;
        }

        std::unique_ptr<IGameSystem> MakeMoverSystem() { return std::make_unique<MoverSystem>(); }
        std::unique_ptr<IGameSystem> MakeRotatorSystem() { return std::make_unique<RotatorSystem>(); }
        std::unique_ptr<IGameSystem> MakeCharacterControllerSystem(PlayerInputSource input)
        {
            return std::make_unique<CharacterControllerSystem>(std::move(input));
        }

        void RegisterBuiltIn(GameRuntime& runtime, PlayerInputSource input)
        {
            runtime.Add(MakeMoverSystem());
            runtime.Add(MakeRotatorSystem());
            runtime.Add(MakeCharacterControllerSystem(std::move(input)));
        }
    }
}
