#include "dxpch.h"
#include "GameSystems.h"
#include "game/AnimationSources.h"
#include "game/Triggers.h"
#include "game/WaterRipples.h"
#include "scene/Scene.h"
#include "physics/ScenePhysics.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace GameSystems
    {
        using namespace DirectX;

        namespace
        {
            constexpr float kStepGlide = 14.0f;          // 1/s: how fast the entity catches up with its feet after a step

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
                        const float seconds = (std::max)(dt, 0.0f);

                        float f = 1.0f;
                        if (m.trigger)
                        {
                            // goes for somebody in the Trigger, and turns back from wherever it is
                            if (Triggers::Occupied(scene, m.trigger)) { rt.out = true; rt.alone = 0.0f; }
                            else if (rt.out && m.pingPong && (rt.alone += seconds) >= m.stay) rt.out = false;
                            rt.time = std::clamp(rt.time + (rt.out ? seconds : -seconds), 0.0f, (std::max)(m.duration, 0.0f));
                            f = m.duration > 1e-4f ? rt.time / m.duration : rt.out ? 1.0f : 0.0f;
                        }
                        else if (rt.time += seconds; m.duration > 1e-4f)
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
                CharacterControllerSystem(PlayerInputSource input, std::shared_ptr<ScenePhysics> physics) : m_Input(std::move(input)), m_Physics(std::move(physics)) {}

                void OnUpdate(Scene& scene, float dt) override
                {
                    const PlayerInput in = m_Input ? m_Input() : PlayerInput{};
                    std::vector<entt::entity> characters;
                    for (const entt::entity id : scene.Registry().view<CharacterControllerComponent, TransformComponent>()) characters.push_back(id);
                    for (const entt::entity id : characters) StepCharacter(scene, *m_Physics, scene.Wrap(id), in, dt);
                }

            private:
                PlayerInputSource m_Input;
                std::shared_ptr<ScenePhysics> m_Physics;
            };

            class PhysicsSystem final : public IGameSystem
            {
            public:
                explicit PhysicsSystem(std::shared_ptr<ScenePhysics> physics) : m_Physics(std::move(physics)) {}
                // Only for a scene that has something to use it (now, or later in the game)
                void OnStart(Scene& scene) override { if (ScenePhysics::Needed(scene)) m_Physics->Begin(scene); }
                void OnUpdate(Scene& scene, float dt) override { if (m_Physics->Running() || ScenePhysics::Needed(scene)) m_Physics->Update(scene, dt); }
                void OnStop(Scene&) override { m_Physics->End(); }

            private:
                std::shared_ptr<ScenePhysics> m_Physics;
            };

            class TriggerSystem final : public IGameSystem
            {
            public:
                void OnStart(Scene& scene) override { m_Watch.Reset(scene); }
                void OnUpdate(Scene& scene, float) override { m_Watch.Update(scene); }
                void OnStop(Scene& scene) override { m_Watch.Reset(scene); }

            private:
                TriggerWatch m_Watch;
            };

            class SpringArmSystem final : public IGameSystem
            {
            public:
                explicit SpringArmSystem(std::shared_ptr<ScenePhysics> physics) : m_Physics(std::move(physics)) {}
                void OnUpdate(Scene& scene, float dt) override
                {
                    std::vector<entt::entity> arms;
                    for (const entt::entity id : scene.Registry().view<SpringArmComponent, TransformComponent>()) arms.push_back(id);
                    for (const entt::entity id : arms) StepSpringArm(scene, *m_Physics, scene.Wrap(id), dt);
                }

            private:
                std::shared_ptr<ScenePhysics> m_Physics;
            };

            // Puts the arm's camera at 'origin' + the arm's turn applied to the arm's offset and length, cut to 'fraction' of it, and
            // returns where that is (world). The camera looks the way the arm looks.
            XMFLOAT3 PlaceAt(Scene& scene, Entity arm, Entity camera, const XMFLOAT3& origin, const SpringArmComponent& a, float distance)
            {
                const XMMATRIX armWorld = WorldNow(scene, arm);
                XMVECTOR scale, turn, position;
                XMFLOAT3 at = origin;
                if (!XMMatrixDecompose(&scale, &turn, &position, armWorld)) return at;
                const XMVECTOR reach = XMVectorSet(a.offset.x, a.offset.y, -(std::max)(a.length, 0.0f), 0.0f);
                const float full = XMVectorGetX(XMVector3Length(reach));
                const float f = full > 1e-5f ? std::clamp(distance / full, 0.0f, 1.0f) : 0.0f;
                XMStoreFloat3(&at, XMVectorAdd(XMLoadFloat3(&origin), XMVectorScale(XMVector3Rotate(reach, turn), f)));

                XMVECTOR det;
                const XMMATRIX toArm = XMMatrixInverse(&det, armWorld);
                if (std::fabs(XMVectorGetX(det)) < 1e-12f) return at;           // a zero scale: the camera cannot be placed under it
                TransformComponent& ct = camera.Get<TransformComponent>();
                XMStoreFloat3(&ct.position, XMVector3TransformCoord(XMLoadFloat3(&at), toArm));
                ct.rotation = { 0.0f, 0.0f, 0.0f, 1.0f };
                return at;
            }

            float ArmReach(const SpringArmComponent& a)
            {
                const float l = (std::max)(a.length, 0.0f);
                return std::sqrt(a.offset.x * a.offset.x + a.offset.y * a.offset.y + l * l);
            }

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

        Entity LookPivot(Scene& scene, Entity character)
        {
            for (Entity child = scene.FirstChild(character); child.IsValid(); child = scene.NextSibling(child))
                if (child.Has<SpringArmComponent>() && child.Has<TransformComponent>()) return child;
            return CharacterCamera(scene, character);
        }

        Entity ArmCamera(Scene& scene, Entity arm)
        {
            return CharacterCamera(scene, arm);            // the same rule: the first child with a camera
        }

        XMMATRIX WorldNow(Scene& scene, Entity entity)
        {
            XMMATRIX world = XMMatrixIdentity();
            for (Entity e = entity; e.IsValid(); e = scene.GetParent(e))   // (row vectors: own, then the parent's, ...)
                if (const TransformComponent* t = e.TryGet<TransformComponent>()) world = XMMatrixMultiply(world, t->Local());
            return world;
        }

        bool PlaceArmCamera(Scene& scene, Entity arm)
        {
            const SpringArmComponent* a = arm.TryGet<SpringArmComponent>();
            Entity camera = ArmCamera(scene, arm);
            if (!a || !camera.IsValid() || !arm.Has<TransformComponent>()) return false;
            XMFLOAT3 origin;
            XMStoreFloat3(&origin, WorldNow(scene, arm).r[3]);
            PlaceAt(scene, arm, camera, origin, *a, ArmReach(*a));
            return true;
        }

        void StepSpringArm(Scene& scene, const ScenePhysics& physics, Entity arm, float dt)
        {
            SpringArmComponent* a = arm.TryGet<SpringArmComponent>();
            Entity camera = ArmCamera(scene, arm);
            if (!a || !camera.IsValid() || !arm.Has<TransformComponent>()) return;
            dt = std::clamp(dt, 0.0f, 0.1f);
            SpringArmRuntime& rt = a->runtime;
            XMFLOAT3 pivot;
            const XMMATRIX armWorld = WorldNow(scene, arm);
            XMStoreFloat3(&pivot, armWorld.r[3]);
            const float reach = ArmReach(*a);
            if (!rt.started) { rt.started = true; rt.origin = pivot; rt.length = reach; }

            // ---- lag: the camera's end of the arm follows the arm, a little late (and never more than maxLag behind)
            if (a->lagSpeed > 0.0f)
            {
                const float k = 1.0f - std::exp(-a->lagSpeed * dt);
                XMVECTOR o = XMVectorLerp(XMLoadFloat3(&rt.origin), XMLoadFloat3(&pivot), k);
                const XMVECTOR behind = XMVectorSubtract(o, XMLoadFloat3(&pivot));
                const float trail = XMVectorGetX(XMVector3Length(behind)), limit = (std::max)(a->maxLag, 0.0f);
                if (trail > limit) o = XMVectorAdd(XMLoadFloat3(&pivot), XMVectorScale(behind, limit / trail));
                XMStoreFloat3(&rt.origin, o);
            }
            else
                rt.origin = pivot;

            // ---- collision: something solid between the arm and where the camera would be pulls it in at once; it eases back out
            float allowed = reach;
            if (a->collide && reach > 1e-4f)
            {
                XMVECTOR scale, turn, position;
                if (XMMatrixDecompose(&scale, &turn, &position, armWorld))
                {
                    const XMVECTOR end = XMVector3Rotate(XMVectorSet(a->offset.x, a->offset.y, -(std::max)(a->length, 0.0f), 0.0f), turn);
                    XMFLOAT3 direction;
                    XMStoreFloat3(&direction, XMVector3Normalize(end));
                    // a ball as large as the margin, so the camera keeps its distance from what it passes as well
                    PhysicsHit hit;
                    const float margin = (std::max)(a->probeMargin, 0.0f);
                    if (physics.SweepSphere(rt.origin, margin, direction, reach, hit))
                    {
                        if (hit.distance > 1e-3f) allowed = hit.distance;
                        else if (physics.Raycast(rt.origin, direction, reach + margin, hit)) allowed = std::clamp(hit.distance - margin, 0.0f, reach);   // the arm itself is that close
                    }
                }
            }
            if (allowed < rt.length) rt.length = allowed;                                     // in: at once (never through a wall)
            else rt.length += (allowed - rt.length) * (1.0f - std::exp(-6.0f * dt));         // out: eased

            PlaceAt(scene, arm, camera, rt.origin, *a, rt.length);
        }

        std::unique_ptr<IGameSystem> MakePhysicsSystem(std::shared_ptr<ScenePhysics> physics) { return std::make_unique<PhysicsSystem>(std::move(physics)); }
        std::unique_ptr<IGameSystem> MakeTriggerSystem() { return std::make_unique<TriggerSystem>(); }
        std::unique_ptr<IGameSystem> MakeSpringArmSystem(std::shared_ptr<ScenePhysics> physics) { return std::make_unique<SpringArmSystem>(std::move(physics)); }

        void StepCharacter(Scene& scene, ScenePhysics& physics, Entity character, const PlayerInput& in, float dt)
        {
            CharacterControllerComponent* c = character.TryGet<CharacterControllerComponent>();
            TransformComponent* t = character.TryGet<TransformComponent>();
            if (!c || !t) return;
            dt = std::clamp(dt, 0.0f, 0.1f);            // a long hitch (loading, a breakpoint) must not throw the character through the ground
            CharacterRuntime& rt = c->runtime;
            Entity eyes = LookPivot(scene, character);      // a camera (first person) or a spring arm holding one (third person)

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
                rt.stepLag = 0.0f;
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

            // ---- walk, jump and fall: physics says where that leads
            float mx = std::clamp(in.moveX, -1.0f, 1.0f), mz = std::clamp(in.moveZ, -1.0f, 1.0f);
            const float amount = std::sqrt(mx * mx + mz * mz);
            if (amount > 1.0f) { mx /= amount; mz /= amount; }          // diagonals are not faster
            const float speed = in.run ? c->runSpeed : c->walkSpeed;
            const float s = std::sin(rt.yaw), co = std::cos(rt.yaw);
            // forward = (sin yaw, 0, cos yaw); right = up x forward = (cos yaw, 0, -sin yaw)
            CharacterMove move;
            move.walk = { (s * mz + co * mx) * speed, 0.0f, (co * mz - s * mx) * speed };
            move.jumpSpeed = in.jump ? (std::max)(c->jumpSpeed, 0.0f) : 0.0f;
            move.gravity = (std::max)(c->gravity, 0.0f);
            const XMFLOAT3 feet{ t->position.x, t->position.y + rt.stepLag, t->position.z };
            const CharacterState now = physics.MoveCharacter(character, { c->radius, c->height, c->stepHeight, c->maxSlope, c->strength }, feet, move, dt);
            rt.verticalSpeed = now.verticalSpeed;
            rt.grounded = now.grounded;
            rt.velocity = now.velocity;
            // a step puts the feet up at once; what one sees glides after them
            const float most = (std::max)(c->stepHeight, 0.0f);
            rt.stepLag = std::clamp((rt.stepLag + now.stepped) * std::exp(-kStepGlide * dt), -most, most);
            if (std::fabs(rt.stepLag) < 1e-4f) rt.stepLag = 0.0f;
            t->position = { now.feet.x, now.feet.y - rt.stepLag, now.feet.z };
        }

        std::unique_ptr<IGameSystem> MakeMoverSystem() { return std::make_unique<MoverSystem>(); }
        std::unique_ptr<IGameSystem> MakeRotatorSystem() { return std::make_unique<RotatorSystem>(); }
        std::unique_ptr<IGameSystem> MakeCharacterControllerSystem(PlayerInputSource input, std::shared_ptr<ScenePhysics> physics)
        {
            return std::make_unique<CharacterControllerSystem>(std::move(input), std::move(physics));
        }

        void RegisterBuiltIn(GameRuntime& runtime, PlayerInputSource input)
        {
            const auto physics = std::make_shared<ScenePhysics>();
            runtime.Add(MakeMoverSystem());
            runtime.Add(MakeRotatorSystem());
            runtime.Add(MakePhysicsSystem(physics));        // after what moves lifts and doors, before who stands on them
            runtime.Add(MakeCharacterControllerSystem(std::move(input), physics));
            runtime.Add(MakeSpringArmSystem(physics));             // after the character: the arm follows where it went this frame
            runtime.Add(MakeTriggerSystem());                      // a game's own systems, added after these, see who entered in this frame
            runtime.Add(MakeWaterRipplesSystem());                 // where everybody went this frame, in the water
            runtime.Add(MakeAnimationSourcesSystem());             // last: how everybody went, and who is in a Trigger, for the animation states
        }
    }
}
