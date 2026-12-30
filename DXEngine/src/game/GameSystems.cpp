#include "dxpch.h"
#include "GameSystems.h"
#include "core/GameClock.h"
#include "game/AnimationSources.h"
#include "game/GameCode.h"
#include "game/SceneChanger.h"
#include "game/PathsSystem.h"
#include "game/Triggers.h"
#include "game/WaterRipples.h"
#include "input/InputActions.h"
#include "physics/ColliderShapes.h"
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
            constexpr float kZoomNotch = 0.88f;          // one notch of the wheel: the arm's length times this
            constexpr float kZoomGlide = 12.0f;          // 1/s: how fast the arm gets there
            constexpr float kFollow = 2.5f;              // 1/s: how fast a camera that follows comes behind who goes on
            constexpr float kTurningPace = 0.35f;        // of its speed: what a steered character keeps while it turns round
            constexpr float kLongAgo = 1000.0f;          // seconds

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

            // What the host says the player does, asked once a frame: asking takes the mouse's movement and the pressed keys out of it
            class InputSystem final : public IGameSystem
            {
            public:
                InputSystem(PlayerInputSource from, std::shared_ptr<PlayerInput> into) : m_From(std::move(from)), m_Into(std::move(into)) {}
                void OnUpdate(Scene&, float) override { *m_Into = m_From ? m_From() : PlayerInput{}; }
                void OnStop(Scene&) override { *m_Into = {}; }

            private:
                PlayerInputSource m_From;
                std::shared_ptr<PlayerInput> m_Into;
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
                    for (const entt::entity id : characters)
                    {
                        Entity e = scene.Wrap(id);
                        const bool driven = e.Get<CharacterControllerComponent>().driver == CharacterDriver::Player;
                        StepCharacter(scene, *m_Physics, e, driven ? InputActions::For(InputActions::Of(scene, e), in) : PlayerInput{}, dt);
                    }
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
            SpringArmComponent* own = arm.TryGet<SpringArmComponent>();
            Entity camera = ArmCamera(scene, arm);
            if (!own || !camera.IsValid() || !arm.Has<TransformComponent>()) return;
            dt = std::clamp(dt, 0.0f, GameClock::kLongestStep);
            SpringArmRuntime& rt = own->runtime;
            rt.zoom = own->CanZoom() ? rt.zoom + (rt.wantedZoom - rt.zoom) * (1.0f - std::exp(-kZoomGlide * dt)) : 1.0f;
            SpringArmComponent zoomed = *own;                // (as long as it is now)
            zoomed.length *= rt.zoom;
            const SpringArmComponent* a = &zoomed;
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
            dt = std::clamp(dt, 0.0f, GameClock::kLongestStep);       // a long hitch (loading, a breakpoint) must not throw the character through the ground
            CharacterRuntime& rt = c->runtime;
            Entity eyes = LookPivot(scene, character);      // a camera (first person) or a spring arm holding one (third person)

            if (!rt.started)
            {
                rt.started = true;
                rt.yaw = rt.heading = YawOf(t->rotation);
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
                rt.grounded = rt.hasStood = rt.jumped = false;
                rt.going = { 0.0f, 0.0f };
            }

            // ---- look: the mouse turns the look and tilts it (mouse down = look down = +X rotation of a +Z forward)
            const float sensitivity = XMConvertToRadians((std::max)(c->lookSensitivity, 0.0f));
            const float maxPitch = XMConvertToRadians(std::clamp(c->maxPitch, 0.0f, 89.9f));
            rt.yaw = std::remainder(rt.yaw + in.lookX * sensitivity, XM_2PI);
            rt.pitch = std::clamp(rt.pitch + in.lookY * sensitivity, -maxPitch, maxPitch);
            rt.sinceLook = in.lookX != 0.0f || in.lookY != 0.0f ? 0.0f : rt.sinceLook + dt;
            if (SpringArmComponent* arm = eyes.IsValid() ? eyes.TryGet<SpringArmComponent>() : nullptr)
            {
                if (arm->CanZoom()) arm->runtime.wantedZoom = std::clamp(arm->runtime.wantedZoom * std::pow(kZoomNotch, in.zoom), arm->nearest / arm->length, arm->farthest / arm->length);
                // nobody looks round and it goes on: the camera comes behind it. The less, the more it comes towards the camera: that is no reason to swing round
                const float speed = std::sqrt(rt.velocity.x * rt.velocity.x + rt.velocity.z * rt.velocity.z);
                if (arm->followAfter > 0.0f && c->facing != CharacterFacing::Camera && rt.sinceLook > arm->followAfter && speed > 0.5f)
                {
                    const float off = std::remainder(rt.heading - rt.yaw, XM_2PI);
                    rt.yaw = std::remainder(rt.yaw + off * (1.0f - std::fabs(off) / XM_PI) * (1.0f - std::exp(-kFollow * dt)), XM_2PI);
                }
            }

            // ---- where it is asked to go, as the camera looks
            float mx = std::clamp(in.moveX, -1.0f, 1.0f), mz = std::clamp(in.moveZ, -1.0f, 1.0f);
            const float amount = std::sqrt(mx * mx + mz * mz);
            if (amount > 1.0f) { mx /= amount; mz /= amount; }          // diagonals are not faster
            const float speed = in.run ? c->runSpeed : c->walkSpeed;
            const float s = std::sin(rt.yaw), co = std::cos(rt.yaw);
            // forward = (sin yaw, 0, cos yaw); right = up x forward = (cos yaw, 0, -sin yaw)
            XMFLOAT2 asked{ (s * mz + co * mx) * speed, (co * mz - s * mx) * speed };
            const float control = rt.grounded ? 1.0f : std::clamp(c->airControl, 0.0f, 1.0f);
            const float now0 = std::sqrt(rt.going.x * rt.going.x + rt.going.y * rt.going.y);

            // ---- the body: with the look, or towards where it is to go
            const float carried = std::clamp(rt.carried.weight, 0.0f, 1.0f), own = 1.0f - carried;      // (how much of it is the animation's, and how much the keys')
            if (carried > 0.0f)
            {
                rt.heading = std::remainder(rt.heading + rt.carried.turn, XM_2PI);
                if (c->facing == CharacterFacing::Camera) rt.yaw = std::remainder(rt.yaw + rt.carried.turn, XM_2PI);       // (there the look is the body's)
            }
            if (c->facing == CharacterFacing::Camera) rt.heading = rt.yaw;
            else if (amount > 1e-3f)
            {
                const float running = c->runSpeed > c->walkSpeed ? std::clamp((now0 - c->walkSpeed) / (c->runSpeed - c->walkSpeed), 0.0f, 1.0f) : 0.0f;
                const float rate = c->turnSpeed > 0.0f && c->runTurnSpeed > 0.0f ? c->turnSpeed + (c->runTurnSpeed - c->turnSpeed) * running : running < 0.5f ? c->turnSpeed : c->runTurnSpeed;
                const float off = std::remainder(std::atan2(asked.x, asked.y) - rt.heading, XM_2PI);
                const float most = rate > 0.0f ? XMConvertToRadians(rate) * dt * control * own : XM_2PI * own;
                rt.heading = std::remainder(rt.heading + std::clamp(off, -most, most), XM_2PI);
            }
            XMStoreFloat4(&t->rotation, XMQuaternionRotationRollPitchYaw(0.0f, rt.heading, 0.0f));
            if (eyes.IsValid())                                          // (a child of the body: what the body turned is taken off again)
                XMStoreFloat4(&eyes.Get<TransformComponent>().rotation, XMQuaternionRotationRollPitchYaw(rt.pitch, std::remainder(rt.yaw - rt.heading, XM_2PI), 0.0f));

            // ---- how fast it goes: at once, or a little faster and slower with every frame
            // ('mean' is how fast on average in this frame: so it gets as far while it changes its speed at any frame rate)
            XMFLOAT2 mean{};
            const auto lagging = [&](float left, float rate) { const float most = rate * dt * control; return rate <= 0.0f ? 0.0f : 0.5f * (left < most ? left / most : 1.0f); };
            const auto towards = [&](float from, float to)
            {
                const float rate = to > from ? c->acceleration : c->braking;
                return rate > 0.0f ? from + std::clamp(to - from, -rate * dt * control, rate * dt * control) : to;
            };
            if (c->facing == CharacterFacing::Steered)
            {
                // only the way it faces; the farther it still has to turn, the slower
                const float ax = std::sin(rt.heading), az = std::cos(rt.heading);
                const float wanted = std::sqrt(asked.x * asked.x + asked.y * asked.y);
                const float straight = wanted > 1e-4f ? (asked.x * ax + asked.y * az) / wanted : 1.0f;
                const float pace = towards(now0, wanted * (std::max)(straight, kTurningPace));
                rt.going = { ax * pace, az * pace };
                const float half = pace + (now0 - pace) * lagging(std::fabs(wanted * (std::max)(straight, kTurningPace) - now0), pace > now0 ? c->acceleration : c->braking);
                mean = { ax * half, az * half };                         // (all of it the way it faces: never sideways)
            }
            else
            {
                const float wanted = std::sqrt(asked.x * asked.x + asked.y * asked.y);
                const float rate = wanted >= now0 && wanted > 0.0f ? c->acceleration : c->braking;
                const float dx = asked.x - rt.going.x, dz = asked.y - rt.going.y, left = std::sqrt(dx * dx + dz * dz), most = rate * dt * control;
                const XMFLOAT2 was = rt.going;
                if (rate <= 0.0f || left <= most) rt.going = asked;
                else rt.going = { rt.going.x + dx * most / left, rt.going.y + dz * most / left };
                const float part = lagging(left, rate);
                mean = { rt.going.x + (was.x - rt.going.x) * part, rt.going.y + (was.y - rt.going.y) * part };
            }

            // ---- jump: also just after it left the ground without one, and pressed just before it lands
            rt.sinceJumpKey = in.jump && !rt.jumpHeld ? 0.0f : rt.sinceJumpKey + dt;
            rt.jumpHeld = in.jump;
            const bool pressed = rt.sinceJumpKey <= (std::max)(c->jumpGrace, 0.0f);
            const bool late = !rt.grounded && !rt.jumped && pressed && rt.sinceGround <= c->jumpGrace && rt.sinceGround > 0.0f;
            const bool jumps = c->jumpSpeed > 0.0f && (late || (rt.grounded && (in.jump || pressed)));

            // ---- walk, jump and fall: physics says where that leads
            CharacterMove move;
            move.walk = { mean.x, 0.0f, mean.y };
            if (carried > 0.0f && dt > 0.0f) move.walk = { mean.x * own + rt.carried.move.x / dt, 0.0f, mean.y * own + rt.carried.move.y / dt };
            move.jumpSpeed = jumps ? c->jumpSpeed : 0.0f;
            move.jumpInAir = late;
            move.gravity = (std::max)(c->gravity, 0.0f);
            const XMFLOAT3 feet{ t->position.x, t->position.y + rt.stepLag, t->position.z };
            const CharacterState now = physics.MoveCharacter(character, { c->radius, c->height, c->stepHeight, c->maxSlope, c->strength }, feet, move, dt);
            rt.verticalSpeed = now.verticalSpeed;
            rt.grounded = now.grounded;
            rt.velocity = now.velocity;
            if (jumps) { rt.jumped = !now.grounded; rt.sinceJumpKey = kLongAgo; }
            if (now.grounded) { rt.jumped = false; rt.sinceGround = 0.0f; rt.hasStood = true; }
            else rt.sinceGround = rt.hasStood ? rt.sinceGround + dt : kLongAgo;
            // a wall took its speed: it has to get going again
            const float meant = std::sqrt(mean.x * mean.x + mean.y * mean.y);
            if (carried > 0.0f)
            {
                // (what it means to go is not what it was asked to: only how much of that came about says something)
                const float walked = std::sqrt(move.walk.x * move.walk.x + move.walk.z * move.walk.z), did = std::sqrt(now.velocity.x * now.velocity.x + now.velocity.z * now.velocity.z);
                if (dt > 0.0f && walked > 0.1f && did < 0.8f * walked) rt.going = { rt.going.x * did / walked, rt.going.y * did / walked };
            }
            else if (dt > 0.0f && meant > 0.1f && std::sqrt(now.velocity.x * now.velocity.x + now.velocity.z * now.velocity.z) < 0.8f * meant)
            {
                if (c->facing != CharacterFacing::Steered) rt.going = { now.velocity.x, now.velocity.z };
                else
                {
                    const float along = (std::max)((now.velocity.x * mean.x + now.velocity.z * mean.y) / meant, 0.0f);
                    rt.going = { rt.going.x * along / meant, rt.going.y * along / meant };
                }
            }
            // a step puts the feet up at once; what one sees glides after them
            const float most = (std::max)(c->stepHeight, 0.0f);
            rt.stepLag = std::clamp((rt.stepLag + now.stepped) * std::exp(-kStepGlide * dt), -most, most);
            if (std::fabs(rt.stepLag) < 1e-4f) rt.stepLag = 0.0f;
            t->position = { now.feet.x, now.feet.y - rt.stepLag, now.feet.z };
        }

        bool FitCharacter(Scene& scene, Entity character)
        {
            CharacterControllerComponent* c = character.TryGet<CharacterControllerComponent>();
            const TransformComponent* t = character.TryGet<TransformComponent>();
            ColliderComponent round;
            round.shape = ColliderShape::Capsule;
            if (!c || !t || !ColliderShapes::Fit(scene, character, round)) return false;
            const auto metres = [&](int axis) { return XMVectorGetX(XMVector3Length(t->World().r[axis])); };
            const float tall = round.size.y * metres(1), top = (round.offset.y + round.size.y * 0.5f) * metres(1);
            const float height = top > tall * 0.6f ? top : tall;              // (a model whose middle is at the feet: that is to be put right, not the capsule)
            if (!(height > 0.01f)) return false;
            c->height = std::clamp(height, 0.1f, 50.0f);
            c->radius = std::clamp((std::min)(round.size.x * metres(0), round.size.z * metres(2)) * 0.5f, c->height * 0.15f, c->height * 0.25f);
            c->radius = (std::max)(c->radius, 0.05f);
            return true;
        }

        std::unique_ptr<IGameSystem> MakeMoverSystem() { return std::make_unique<MoverSystem>(); }
        std::unique_ptr<IGameSystem> MakeRotatorSystem() { return std::make_unique<RotatorSystem>(); }
        std::unique_ptr<IGameSystem> MakeCharacterControllerSystem(PlayerInputSource input, std::shared_ptr<ScenePhysics> physics)
        {
            return std::make_unique<CharacterControllerSystem>(std::move(input), std::move(physics));
        }

        void RegisterBuiltIn(GameRuntime& runtime, PlayerInputSource input)
        {
            RegisterWithGame(runtime, std::move(input), nullptr);
        }

        std::string RegisterWithGame(GameRuntime& runtime, PlayerInputSource input, GameCode::Entry entry, GameCode::SceneAsker goTo)
        {
            const auto physics = std::make_shared<ScenePhysics>();
            const auto player = std::make_shared<PlayerInput>();
            const PlayerInputSource now = [player] { return *player; };
            GameCode own(ComponentRegistry::Get(), now, physics, std::move(goTo));
            const std::string failed = own.Take(entry);

            runtime.Add(std::make_unique<InputSystem>(std::move(input), player));      // first: everybody after it sees the same keys
            own.MoveInto(runtime, GameCode::BeforeMovement);
            runtime.Add(MakeMoverSystem());
            runtime.Add(MakeRotatorSystem());
            runtime.Add(MakePathsSystem());
            runtime.Add(MakeKeyframesSystem());
            runtime.Add(MakeAnimationEventsSystem());       // what the animations of the frame before did, and where they went:
            runtime.Add(MakeRootMotionSystem());            // before the physics, which holds a character back that is carried into a wall
            runtime.Add(MakePhysicsSystem(physics));        // after what moves lifts and doors, before who stands on them
            runtime.Add(MakeCharacterControllerSystem(now, physics));
            runtime.Add(MakeSpringArmSystem(physics));             // after the character: the arm follows where it went this frame
            runtime.Add(MakeTriggerSystem());
            own.MoveInto(runtime, GameCode::AfterTriggers);        // they see who entered in this frame, and what follows sees what they did
            runtime.Add(MakeSceneDoorSystem());                    // who went into one this frame: the host's SceneChanger takes them there
            runtime.Add(MakeParticlesSystem(physics));             // who is where is known: what waits for them begins
            runtime.Add(MakeSoundsSystem(physics));                // what is behind a wall (SoundHost plays them)
            runtime.Add(MakeWaterRipplesSystem());                 // where everybody went this frame, in the water
            runtime.Add(MakeAnimationSourcesSystem(now));          // last: how everybody went, which keys are pressed, and who is in a Trigger, for the animation states
            return failed;
        }
    }
}
