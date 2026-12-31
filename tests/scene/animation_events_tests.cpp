// Animation events (AnimationEvents.h) and root motion (RootMotion.h). No GPU, no window.
//
//   * what a step passes: once, whatever the steps' length, over the end, backwards, at the very start and end
//   * which clip is heard: the one seen the most, the new state, one that was left at its end but not one that was interrupted
//   * an Animator without states: once, over and over, there and back, a blend, a time that is dragged
//   * a clip's way: straight on, turning, a root that never moves, lying down, the sway of a walk; the picture stays, picture and way together are
//     the clip as it was made
//   * in the game: an entity goes along, a character does through its controller, walls hold it, the keys count as much as is left; what events do
//   * saved and loaded, copies, linked copies; where the feet come down
#include "game/BuiltinComponents.h"
#include "game/GameSystems.h"
#include "scene/ColliderComponent.h"
#include "scene/AnimationSystem.h"
#include "scene/ComponentRegistry.h"
#include "scene/ComponentSerialization.h"
#include "scene/ParticleSystem.h"
#include "scene/Scene.h"
#include "scene/SceneSerializer.h"
#include "scene/TransformSystem.h"
#include "scene/animation/AnimationEvents.h"
#include "scene/AnimationEventsJson.h"
#include "scene/animation/AnimationSetup.h"
#include "scene/animation/AnimationStatePlayer.h"
#include "scene/animation/RootMotion.h"
#include "scene/keyframes/Keyframes.h"
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>

using namespace DXEngine;
using namespace DirectX;

static int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)
static bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

// ------------------------------------------------------------------ clips made here
struct Pic { XMFLOAT3 at{}; float yaw = 0.0f; };
static std::shared_ptr<AnimationClip> Clip(const char* name, float seconds, const std::function<Pic(float)>& hips, const char* bone = "hips", int keys = 60)
{
    auto clip = std::make_shared<AnimationClip>(name, seconds * 30.0f);
    std::vector<Keyframe> k;
    for (int i = 0; i <= keys; ++i)
    {
        const float t = static_cast<float>(i) / keys;
        const Pic p = hips(t);
        Keyframe f; f.TimeStamp = t * seconds * 30.0f; f.Translation = p.at;
        XMStoreFloat4(&f.Rotation, XMQuaternionRotationRollPitchYaw(0, p.yaw, 0));
        k.push_back(f);
    }
    clip->AddBoneAnimation(bone, k);
    return clip;
}
static std::shared_ptr<AnimationClip> Still(const char* name, float seconds) { return Clip(name, seconds, [](float) { return Pic{ { 0, 1, 0 } }; }); }
static std::shared_ptr<AnimationClip> Along(const char* name, float seconds, float metres) { return Clip(name, seconds, [=](float t) { return Pic{ { 0, 1, metres * t } }; }); }

// a root that never moves, the hips, and a head 0.8 m over them
static std::shared_ptr<Skeleton> Body()
{
    auto s = std::make_shared<Skeleton>();
    Bone root; root.Name = "root"; s->AddBone(root);
    Bone hips; hips.Name = "hips"; hips.ParentIndex = 0; XMStoreFloat4x4(&hips.LocalTransform, XMMatrixTranslation(0, 1, 0)); s->AddBone(hips);
    Bone head; head.Name = "head"; head.ParentIndex = 1; XMStoreFloat4x4(&head.LocalTransform, XMMatrixTranslation(0, 0.8f, 0)); s->AddBone(head);
    return s;
}

static Entity Animated(Scene& scene, const std::vector<std::shared_ptr<AnimationClip>>& clips, const char* name = "Somebody")
{
    Entity e = scene.CreateEntity(name);
    if (!e.Has<TransformComponent>()) e.Add<TransformComponent>();
    AnimatorComponent a;
    a.skeleton = Body(); a.clips = clips; a.blendTime = 0.0f;
    e.Add<AnimatorComponent>(std::move(a));
    return e;
}
static AnimationEvent At(const char* clip, float at, const char* name) { AnimationEvent e; e.clip = clip; e.at = at; e.name = name; return e; }
static XMFLOAT3 BoneAt(Entity e, int bone) { const XMFLOAT4X4& m = e.Runtime<AnimatorComponent>().boneMatrices.at(bone); return { m._14, m._24, m._34 }; }

// ------------------------------------------------------------------ what a step passes
static void OncePerPass()
{
    std::mt19937 random(7);
    for (const float speed : { 1.0f, -1.0f, 0.37f })
        for (const float at : { 0.0f, 0.25f, 0.5f, 1.0f / 3.0f, 1.0f })
        {
            Scene scene;
            Entity e = Animated(scene, { Still("walk", 0.7f) });
            e.Get<AnimatorComponent>().speed = speed;
            e.Add<AnimationEventsComponent>().events = { At("walk", at, "Step") };
            std::uniform_real_distribution<float> step(0.001f, 0.11f);
            double played = 0.0;
            int happened = 0;
            while (played < 40.0)
            {
                const float dt = step(random);
                played += dt * std::fabs(speed);
                AnimationSystem::Update(scene, dt);
                happened += AnimationEvents::Happened(e.Runtime<AnimationEventsComponent>(), "Step");
            }
            CHECK(std::abs(happened - static_cast<int>(played / 0.7)) <= 1);          // (one more or less for where it stands now)
        }
    // steps that end exactly on it: in one of the two, never in both and never in none
    for (const float at : { 0.0f, 0.5f, 1.0f })
    {
        Scene scene;
        Entity e = Animated(scene, { Still("walk", 1.0f) });
        e.Add<AnimationEventsComponent>().events = { At("walk", at, "Step") };
        int happened = 0;
        for (int i = 0; i < 40; ++i) { AnimationSystem::Update(scene, 0.25f); happened += AnimationEvents::Happened(e.Runtime<AnimationEventsComponent>(), "Step"); }
        CHECK(happened == (at == 0.0f ? 11 : 10));               // (at its start: also when it began)
    }
    // over the end, in order; a step of several rounds; nothing happens while nothing moves
    Scene scene;
    Entity e = Animated(scene, { Still("walk", 1.0f), Still("other", 1.0f) });
    AnimationEventsComponent& events = e.Add<AnimationEventsComponent>();
    events.events = { At("walk", 0.1f, "B"), At("walk", 0.9f, "A"), At("other", 0.5f, "C") };
    AnimationSystem::Update(scene, 0.8f);
    CHECK(e.Runtime<AnimationEventsComponent>().happened.size() == 1 && e.Runtime<AnimationEventsComponent>().happened[0].name == "B" && e.Runtime<AnimationEventsComponent>().happened[0].event == 0);
    AnimationSystem::Update(scene, 0.4f);
    CHECK(e.Runtime<AnimationEventsComponent>().happened.size() == 2 && e.Runtime<AnimationEventsComponent>().happened[0].name == "A" && e.Runtime<AnimationEventsComponent>().happened[1].name == "B");
    AnimationSystem::Update(scene, 0.0f);
    CHECK(e.Runtime<AnimationEventsComponent>().happened.empty());
    AnimationSystem::Update(scene, 3.0f);
    CHECK(AnimationEvents::Happened(e.Runtime<AnimationEventsComponent>(), "A") == 3 && AnimationEvents::Happened(e.Runtime<AnimationEventsComponent>(), "B") == 3 && AnimationEvents::Happened(e.Runtime<AnimationEventsComponent>(), "C") == 0);
    AnimationSystem::Update(scene, 5000.0f);
    CHECK(e.Runtime<AnimationEventsComponent>().happened.size() <= 10);                 // (asleep for an hour and a half: not every footstep of it)
}

static void WithoutStates()
{
    Scene scene;
    Entity e = Animated(scene, { Still("a", 1.0f), Still("b", 1.0f) });
    AnimatorComponent& a = e.Get<AnimatorComponent>();
    AnimationEventsComponent& events = e.Add<AnimationEventsComponent>();
    events.events = { At("a", 0.5f, "A"), At("a", 1.0f, "End"), At("b", 0.0f, "Start"), At("b", 0.5f, "B") };
    const auto run = [&](float seconds, float step = 0.1f)
    {
        std::string all;
        for (float t = 0.0f; t < seconds - 1e-4f; t += step) { AnimationSystem::Update(scene, step); for (const auto& h : e.Runtime<AnimationEventsComponent>().happened) all += h.name + " "; }
        return all;
    };
    a.mode = PlaybackMode::Once;
    CHECK(run(3.0f) == "A End ");
    a.mode = PlaybackMode::PingPong; AnimationSystem::SetClip(e, 0); a.playing = true;
    CHECK(run(2.05f, 0.05f) == "A End A ");
    // dragged over it: that was not played
    a.mode = PlaybackMode::Loop; AnimationSystem::SetClip(e, 0);
    run(0.1f);
    a.time = 0.8f;
    CHECK(run(0.1f).empty());
    // a blend: what is left is not heard any more, what comes is from its start
    AnimationSystem::SetClip(e, 0);
    run(0.3f);
    AnimationSystem::CrossFade(e, 1, 0.5f);
    CHECK(run(0.6f, 0.05f) == "Start B ");
    // paused
    AnimationSystem::Pause(a);
    CHECK(run(2.0f).empty());
    // the editor holds one picture: nothing happens and nothing goes on, and afterwards it plays from where it was
    a.clips.push_back(Along("far", 1.0f, 8.0f));
    AnimationSystem::Play(a);
    const float was = a.time;
    e.Runtime<AnimationEventsComponent>().lookClip = "far"; e.Runtime<AnimationEventsComponent>().lookPart = 0.25f;
    AnimationSystem::Update(scene, 0.1f);
    CHECK(Near(BoneAt(e, 1).z, 2.0f) && e.Runtime<AnimationEventsComponent>().happened.empty() && a.time == was);
    AnimationSystem::Update(scene, 0.1f);
    CHECK(Near(BoneAt(e, 1).z, 0.0f) && a.time != was);
}

// ------------------------------------------------------------------ with states
struct Rig
{
    Scene scene;
    Entity e;
    AnimationStatesComponent* states;
    AnimationEventsComponent* events;
    explicit Rig(const std::vector<std::shared_ptr<AnimationClip>>& clips) : e(Animated(scene, clips))
    {
        e.Add<AnimationStatesComponent>();
        e.Add<AnimationEventsComponent>();
        states = &e.Get<AnimationStatesComponent>(); events = &e.Get<AnimationEventsComponent>();
    }
    AnimationState& State(const char* name, std::vector<AnimationMotion> clips, bool loop = true)
    {
        AnimationState& s = AnimationStates::AddState(*states, name);
        s.clips = std::move(clips); s.loop = loop;
        return s;
    }
    void Way(const char* from, const char* to, float seconds, std::vector<AnimationCondition> conditions, AnimationMoment moment = AnimationMoment::Any)
    {
        AnimationTransition t; t.from = from; t.to = to; t.seconds = seconds; t.conditions = std::move(conditions); t.moment = moment;
        states->transitions.push_back(t);
    }
    std::string Run(float seconds, float step = 0.05f)
    {
        std::string all;
        for (int i = 0, n = static_cast<int>(std::lround(seconds / step)); i < n; ++i) { AnimationSystem::Update(scene, step); for (const auto& h : e.Runtime<AnimationEventsComponent>().happened) all += h.name + " "; }
        return all;
    }
};

static void WhoIsHeard()
{
    {   // a walk and a run in one state: one footstep a step, however they are mixed
        Rig r({ Still("walk", 1.0f), Still("run", 0.6f), Still("idle", 2.0f) });
        AnimationStates::AddValue(*r.states, "Speed", AnimationValueKind::Number).smooth = 0.0f;
        r.State("Move", { { "idle", 0.0f, false }, { "walk", 1.0f }, { "run", 3.0f } }).blendBy = "Speed";
        r.events->events = { At("walk", 0.25f, "Foot"), At("walk", 0.75f, "Foot"), At("run", 0.25f, "Foot"), At("run", 0.75f, "Foot"), At("idle", 0.5f, "Breath") };
        AnimationStates::SetNumber(r.e, "Speed", 0.0f);
        CHECK(r.Run(2.0f) == "Breath ");
        AnimationStates::SetNumber(r.e, "Speed", 2.1f);    // (their length is mixed: 0.78 s)
        const std::string steps = r.Run(7.8f, 0.01f);
        const int n = static_cast<int>(steps.size() / 5);
        CHECK(n >= 19 && n <= 21 && steps.find("Breath") == std::string::npos);
        // faster and faster over the middle: no foot twice
        r.Run(0.01f);
        int count = 0;
        const float phase = r.e.Runtime<AnimationStatesComponent>().player->Progress();
        float gone = 0.0f, last = phase;
        for (int i = 0; i < 400; ++i)
        {
            AnimationStates::SetNumber(r.e, "Speed", 1.0f + 2.0f * (i % 100) / 100.0f);
            AnimationSystem::Update(r.scene, 0.01f);
            count += AnimationEvents::Happened(r.e.Runtime<AnimationEventsComponent>(), "Foot");
            const float now = r.e.Runtime<AnimationStatesComponent>().player->Progress();
            gone += now >= last ? now - last : now + 1.0f - last;
            last = now;
        }
        CHECK(std::fabs(count - gone * 2.0f) <= 1.01f);
    }
    {   // an attack that is interrupted does not hit; one that is over has all of its events
        Rig r({ Still("idle", 1.0f), Still("attack", 1.0f) });
        AnimationStates::AddValue(*r.states, "Attack", AnimationValueKind::Signal);
        AnimationStates::AddValue(*r.states, "Hurt", AnimationValueKind::Signal);
        r.State("Idle", { { "idle" } });
        r.State("Attack", { { "attack" } }, false);
        r.Way("Idle", "Attack", 0.2f, { { "Attack", AnimationTest::Fired } });
        r.Way("Attack", "Idle", 0.3f, { { "Hurt", AnimationTest::Fired } });
        r.Way("Attack", "Idle", 0.3f, {}, AnimationMoment::AtEnd);
        r.events->events = { At("attack", 0.0f, "Begin"), At("attack", 0.1f, "Swing"), At("attack", 0.5f, "Hit"), At("attack", 0.95f, "Ready"), At("attack", 1.0f, "Over") };
        r.Run(0.5f);
        AnimationStates::Fire(r.e, "Attack");
        CHECK(r.Run(2.0f) == "Begin Swing Hit Ready Over ");     // (also what is in the blend out of it, and in the one into it)
        AnimationStates::Fire(r.e, "Attack");
        CHECK(r.Run(0.4f) == "Begin Swing ");
        AnimationStates::Fire(r.e, "Hurt");
        CHECK(r.Run(2.0f).empty());
        // started over at once from code
        AnimationStates::GoTo(r.e, "Attack", 0.0f);
        CHECK(r.Run(0.05f) == "Begin ");
    }
    {   // left at its end, one that repeats: only to the end of that round
        Rig r({ Still("dance", 1.0f), Still("idle", 1.0f) });
        r.State("Dance", { { "dance" } });
        r.State("Idle", { { "idle" } });
        r.Way("Dance", "Idle", 0.4f, {}, AnimationMoment::AtEnd);
        r.events->events = { At("dance", 0.02f, "First"), At("dance", 0.9f, "Last") };
        CHECK(r.Run(2.0f, 0.07f) == "First Last ");
    }
    {   // backwards
        Rig r({ Still("a", 1.0f), Still("own", 0.5f) });
        r.State("Back", { { "a" } }).speed = -1.0f;
        r.events->events = { At("a", 0.2f, "Early"), At("a", 0.8f, "Late"), At("a", 1.0f, "End") };
        CHECK(r.Run(0.95f) == "End Late Early ");
    }
}

// ------------------------------------------------------------------ the way of a clip
static void TheWay()
{
    const XMFLOAT3 up{ 0, 1, 0 };
    const auto body = Body();
    const auto step = [](float from, float to, int rounds = 0, bool back = false) { AnimationSpan s; s.from = from; s.to = to; s.rounds = rounds; s.backwards = back; return s; };
    {
        const RootMotion::Path p = RootMotion::PathOf(*Along("lunge", 1.0f, 3.0f), *body, up);
        CHECK(p.bone == 1 && p.travels && !p.turns && Near(p.distance, 3.0f));       // (the root stands still: the hips carry it)
        CHECK(Near(RootMotion::Along(p, step(0.2f, 0.4f)).move.z, 0.6f));
        CHECK(Near(RootMotion::Along(p, step(0.9f, 0.1f, 1)).move.z, 0.6f));         // over the end: no jump back
        CHECK(Near(RootMotion::Along(p, step(0.9f, 0.1f, 3)).move.z, 6.6f));
        CHECK(Near(RootMotion::Along(p, step(0.2f, 0.4f, 0, true)).move.z, -0.6f));
        CHECK(Near(RootMotion::Along(p, step(0.9f, 0.1f, 1, true)).move.z, -0.6f));
        CHECK(RootMotion::Along(p, step(0.3f, 0.3f)).move.z == 0.0f);
    }
    // in place, with the sway and the bounce of a walk: nobody goes
    const auto sway = Clip("walk", 1.0f, [](float t) { return Pic{ { 0.05f * std::sin(t * XM_2PI), 1.0f + 0.05f * std::cos(t * XM_2PI), 0.03f * std::sin(t * 2 * XM_2PI) }, 0.2f * std::sin(t * XM_2PI) }; });
    CHECK(!RootMotion::PathOf(*sway, *body, up).Goes());
    CHECK(!RootMotion::PathOf(*Still("idle", 1.0f), *body, up).Goes());
    {   // round once and more, on the spot
        const auto spin = Clip("spin", 1.0f, [](float t) { return Pic{ { 0, 1, 0 }, t * 3.0f * XM_PI }; });
        const RootMotion::Path p = RootMotion::PathOf(*spin, *body, up);
        CHECK(p.turns && !p.travels && Near(p.turned, 3.0f * XM_PI, 0.01f));
        CHECK(Near(RootMotion::Along(p, step(0.0f, 1.0f)).turn, 3.0f * XM_PI, 0.01f));
    }
    {   // tipped over is not turned round: a fall to the side, a horse that rears past upright with a twist, a roll forwards; a roll that comes out facing left is
        const auto tips = [&](const std::function<XMVECTOR(float)>& turned)
        {
            auto clip = std::make_shared<AnimationClip>("tips", 30.0f);
            std::vector<Keyframe> k;
            for (int i = 0; i <= 60; ++i) { Keyframe f; f.TimeStamp = i * 0.5f; f.Translation = { 0, 1, 0 }; XMStoreFloat4(&f.Rotation, turned(i / 60.0f)); k.push_back(f); }
            clip->AddBoneAnimation("hips", k);
            return RootMotion::PathOf(*clip, *body, up);
        };
        const auto pitch = [](float a) { return XMQuaternionRotationRollPitchYaw(a, 0, 0); };
        const auto yaw = [](float a) { return XMQuaternionRotationRollPitchYaw(0, a, 0); };
        CHECK(!tips([](float t) { return XMQuaternionRotationRollPitchYaw(0, 0.6f * t * t, 1.7f * t); }).Goes());
        CHECK(Near(tips([&](float t) { return XMQuaternionMultiply(yaw(2.5f * std::sin(t * XM_PI)), pitch(-1.9f * std::sin(t * XM_PI))); }).turned, 0.0f, 0.01f));     // (turns as it rears, and back)
        CHECK(!tips([&](float t) { return pitch(t * XM_2PI); }).Goes());
        const RootMotion::Path p = tips([&](float t) { return XMQuaternionMultiply(pitch(t * XM_2PI), yaw(-XM_PIDIV2 * t)); });
        CHECK(p.turns && !p.travels && Near(p.turned, -XM_PIDIV2, 0.02f));
        float most = 0.0f;
        for (size_t i = 1; i < p.places.size(); ++i) most = (std::max)(most, std::fabs(p.places[i].turn - p.places[i - 1].turn));
        CHECK(most < 0.15f);                                     // (evenly, not in one go)
    }
    {   // how far, in the world: a lunge there and back
        const RootMotion::Path p = RootMotion::PathOf(*Clip("poke", 1.0f, [](float t) { return Pic{ { 0, 1, 2.0f * std::sin(t * XM_PI) } }; }), *body, up);
        CHECK(p.travels && Near(RootMotion::Metres(p, XMMatrixScaling(3, 3, 3)), 0.0f, 0.01f) && Near(RootMotion::Metres(p, XMMatrixScaling(3, 3, 3), true), 6.0f, 0.02f));
    }
    {   // a bend: small steps put together end where the clip does, and lead on in the new direction
        const auto bend = Clip("bend", 1.0f, [](float t) { const float a = t * XM_PIDIV2; return Pic{ { 2.0f - 2.0f * std::cos(a), 1.0f, 2.0f * std::sin(a) }, a }; });
        const RootMotion::Path p = RootMotion::PathOf(*bend, *body, up);
        CHECK(p.travels && p.turns && Near(p.turned, XM_PIDIV2, 0.01f));
        XMMATRIX e = XMMatrixIdentity();
        const auto go = [&](int n)
        {
            for (int i = 0; i < n; ++i)
            {
                const RootMotionStep s = RootMotion::Along(p, step(static_cast<float>(i) / n, static_cast<float>(i + 1) / n));
                e = XMMatrixRotationY(s.turn) * XMMatrixTranslation(s.move.x, s.move.y, s.move.z) * e;
            }
        };
        go(37);
        CHECK(Near(XMVectorGetX(e.r[3]), 2.0f, 0.01f) && Near(XMVectorGetZ(e.r[3]), 2.0f, 0.01f));
        go(11); go(5); go(1);
        CHECK(Near(XMVectorGetX(e.r[3]), 0.0f, 0.03f) && Near(XMVectorGetZ(e.r[3]), 0.0f, 0.03f));     // a whole circle
    }
    {   // a rig that lies down in centimetres (up is its +Z) and is put upright by what is above the root
        auto lying = std::make_shared<Skeleton>();
        Bone root; root.Name = "hips"; XMStoreFloat4x4(&root.RootParentTransform, XMMatrixScaling(100, 100, 100) * XMMatrixRotationX(XM_PIDIV2)); lying->AddBone(root);
        Bone head; head.Name = "head"; head.ParentIndex = 0; XMStoreFloat4x4(&head.LocalTransform, XMMatrixTranslation(0, 1.8f, 0)); lying->AddBone(head);
        const auto lunge = Clip("lunge", 1.0f, [](float t) { return Pic{ { 0, 1, 2.0f * t }, t * 1.5f }; });
        const XMFLOAT3 z{ 0, 0, 1 };
        const RootMotion::Path p = RootMotion::PathOf(*lunge, *lying, z);
        CHECK(p.travels && p.turns && Near(p.distance, 200.0f, 0.1f) && Near(p.turned, 1.5f, 0.01f));
        const RootMotionStep s = RootMotion::Along(p, step(0.0f, 0.5f));
        CHECK(std::fabs(s.move.z) < 0.01f && Near(XMVectorGetX(XMVector3Length(XMLoadFloat3(&s.move))), 100.0f, 0.5f));
    }
    CHECK(RootMotion::PathOf(*Along("x", 1, 3), *body, up, "nobody").bone == -1 && RootMotion::PathOf(*Along("x", 1, 3), *body, up, "head").bone == 2);
    // which way is up
    const XMFLOAT3 a = RootMotion::UpOf(XMMatrixRotationY(1.0f)), b = RootMotion::UpOf(XMMatrixScaling(0.01f, 0.01f, 0.01f) * XMMatrixRotationX(-XM_PIDIV2)), c = RootMotion::UpOf(XMMatrixRotationX(XM_PI)), d = RootMotion::UpOf(XMMatrixRotationZ(0.4f));
    CHECK(a.y == 1.0f && b.z == 1.0f && c.y == -1.0f && d.y == 1.0f);
}

// The picture without the way, put where the way leads, is the clip as it was made.
static void PictureAndWay()
{
    const auto body = Body();
    const auto wild = Clip("wild", 1.3f, [](float t) { return Pic{ { 0.4f + 1.5f * t + 0.1f * std::sin(t * 9.0f), 1.0f + 0.2f * std::sin(t * 5.0f), 2.0f * t * t }, 0.3f + t * 4.0f }; }, "hips", 78);
    for (const XMMATRIX& above : { XMMatrixIdentity(), XMMatrixScaling(100, 100, 100) * XMMatrixRotationX(XM_PIDIV2) })
    {
        XMStoreFloat4x4(&body->GetBone(0).RootParentTransform, above);
        const XMFLOAT3 up = XMVectorGetY(XMVector3TransformNormal(XMVectorSet(0, 1, 0, 0), above)) > 0.5f ? XMFLOAT3{ 0, 1, 0 } : XMFLOAT3{ 0, 0, 1 };
        const RootMotion::Path path = RootMotion::PathOf(*wild, *body, up);
        CHECK(path.travels && path.turns);
        Pose bind, made, still;
        AnimationPose::BindPose(*body, bind);
        const auto tracks = AnimationPose::Bind(*wild, *body);
        const float unit = up.y > 0.5f ? 1.0f : 100.0f;
        for (float part = 0.0f; part <= 1.0f; part += 0.05f)
        {
            AnimationPose::Sample(*wild, tracks, bind, part * 1.3f, made);
            still = made;
            RootMotion::TakeOut(path, *body, part, still);
            std::vector<XMMATRIX> m, s;
            AnimationPose::ToModelMatrices(*body, made, m);
            AnimationPose::ToModelMatrices(*body, still, s);
            AnimationSpan span; span.to = part;
            const RootMotionStep step = RootMotion::Along(path, span);
            const XMMATRIX way = XMMatrixRotationAxis(XMLoadFloat3(&up), step.turn) * XMMatrixTranslationFromVector(XMLoadFloat3(&step.move));
            for (size_t b = 0; b < m.size(); ++b)
            {
                const XMMATRIX both = s[b] * way;
                float worst = 0.0f;
                for (int r = 0; r < 4; ++r) { XMFLOAT4 q; XMStoreFloat4(&q, XMVectorAbs(both.r[r] - m[b].r[r])); worst = (std::max)({ worst, q.x, q.y, q.z }); }
                if (b == 0) continue;                            // (the root that never moved stays where the entity goes)
                CHECK(worst < 0.004f * unit);
            }
            // and the hips are over the place where they began
            const XMVECTOR off = s[1].r[3] - m[0].r[3];
            XMFLOAT3 o; XMStoreFloat3(&o, off);
            CHECK(Near(o.x, 0.4f * unit, 0.01f * unit));
        }
    }
}

// ------------------------------------------------------------------ the pictures of an Animator
static void ThePictureStays()
{
    Scene scene;
    Entity e = Animated(scene, { Along("lunge", 1.0f, 3.0f), Still("idle", 1.0f) });
    AnimationSystem::Update(scene, 0.5f);
    CHECK(Near(BoneAt(e, 1).z, 1.5f));                           // without the component: as it was made
    RootMotionComponent& root = e.Add<RootMotionComponent>();
    AnimationSystem::Update(scene, 0.25f);
    CHECK(Near(BoneAt(e, 1).z, 0.0f) && Near(BoneAt(e, 1).y, 1.0f) && Near(e.Runtime<RootMotionComponent>().step.move.z, 0.75f) && e.Runtime<RootMotionComponent>().step.weight == 1.0f);
    AnimationSystem::Update(scene, 0.0f);
    CHECK(e.Runtime<RootMotionComponent>().step.weight == 0.0f && e.Runtime<RootMotionComponent>().step.move.z == 0.0f);
    AnimationSystem::Update(scene, 0.5f);
    CHECK(Near(e.Runtime<RootMotionComponent>().step.move.z, 1.5f));                 // over the end
    // blended into one that goes nowhere: less and less of it
    AnimationSystem::CrossFade(e, 1, 0.4f);
    AnimationSystem::Update(scene, 0.2f);
    CHECK(Near(e.Runtime<RootMotionComponent>().step.weight, 0.5f, 0.01f) && Near(e.Runtime<RootMotionComponent>().step.move.z, 0.3f, 0.01f) && Near(BoneAt(e, 1).z, 0.0f));
    AnimationSystem::Update(scene, 0.3f);
    CHECK(e.Runtime<RootMotionComponent>().step.weight == 0.0f);
    // left out: it stays as it was made
    root.leaveOut = { "lunge" };
    AnimationSystem::SetClip(e, 0);
    AnimationSystem::Update(scene, 0.5f);
    CHECK(BoneAt(e, 1).z > 1.0f && e.Runtime<RootMotionComponent>().step.weight == 0.0f);
    root.leaveOut.clear();
    AnimationSystem::Update(scene, 0.1f);
    CHECK(Near(BoneAt(e, 1).z, 0.0f));

    // the same with states
    Rig r({ Along("lunge", 1.0f, 3.0f), Along("walk", 1.0f, 1.0f), Still("idle", 1.0f) });
    AnimationStates::AddValue(*r.states, "Speed", AnimationValueKind::Number).smooth = 0.0f;
    r.State("Move", { { "idle", 0.0f, false }, { "walk", 1.0f }, { "lunge", 3.0f } }).blendBy = "Speed";
    r.State("Lunge", { { "lunge" } }, false);
    RootMotionComponent& moved = r.e.Add<RootMotionComponent>();
    AnimationSystem::Update(r.scene, 0.1f);
    CHECK(r.e.Runtime<RootMotionComponent>().step.weight == 0.0f);
    AnimationStates::SetNumber(r.e, "Speed", 0.5f);
    AnimationSystem::Update(r.scene, 0.1f);
    CHECK(Near(r.e.Runtime<RootMotionComponent>().step.weight, 0.5f) && Near(r.e.Runtime<RootMotionComponent>().step.move.z, 0.05f));
    AnimationStates::SetNumber(r.e, "Speed", 2.0f);
    AnimationSystem::Update(r.scene, 0.1f);
    CHECK(Near(r.e.Runtime<RootMotionComponent>().step.weight, 1.0f) && Near(r.e.Runtime<RootMotionComponent>().step.move.z, 0.2f) && Near(BoneAt(r.e, 1).z, 0.0f));
    AnimationStates::GoTo(r.e, "Lunge", 0.0f);
    float gone = 0.0f;
    for (int i = 0; i < 40; ++i) { AnimationSystem::Update(r.scene, 0.05f); gone += r.e.Runtime<RootMotionComponent>().step.move.z; }
    CHECK(Near(gone, 3.0f, 0.01f));                              // once: all of it, and then it stands
}

// ------------------------------------------------------------------ in the game
static void Frame(GameRuntime& game, Scene& scene, float dt) { game.Update(scene, dt); AnimationSystem::Update(scene, dt); TransformSystem::Update(scene); }

static void SomethingGoesAlong()
{
    Scene scene;
    Entity e = Animated(scene, { Clip("bend", 1.0f, [](float t) { return Pic{ { 0, 1, 2.0f * t }, t * XM_PIDIV2 }; }) });
    e.Get<AnimatorComponent>().mode = PlaybackMode::Once;
    e.Get<TransformComponent>().position = { 5, 0, 5 };
    e.Get<TransformComponent>().scale = { 2, 2, 2 };
    XMStoreFloat4(&e.Get<TransformComponent>().rotation, XMQuaternionRotationRollPitchYaw(0, XM_PIDIV2, 0));
    e.Add<RootMotionComponent>();
    AnimationSystem::Update(scene, 0.3f);                        // (the editor's preview, before Play)
    CHECK(e.Get<TransformComponent>().position.x == 5.0f);
    AnimationSystem::SetClip(e, 0);
    GameRuntime game;
    GameSystems::RegisterBuiltIn(game);
    game.Start(scene);
    for (int i = 0; i < 80; ++i) Frame(game, scene, 1.0f / 60.0f);
    const TransformComponent& t = e.Get<TransformComponent>();
    CHECK(Near(t.position.x, 9.0f, 0.01f) && Near(t.position.y, 0.0f) && Near(t.position.z, 5.0f, 0.01f));    // its forward is +X, and it is twice as big
    XMFLOAT3 f; XMStoreFloat3(&f, XMVector3Rotate(XMVectorSet(0, 0, 1, 0), XMLoadFloat4(&t.rotation)));
    CHECK(Near(f.z, -1.0f, 0.01f));                              // turned a quarter further
    game.Stop(scene);
}

struct Hero
{
    Scene scene;
    Entity body, model;
    PlayerInput in;
    GameRuntime game;
    Hero(const std::vector<std::shared_ptr<AnimationClip>>& clips, CharacterFacing facing = CharacterFacing::Movement)
    {
        Entity floor = scene.CreateEntity("Floor");
        if (!floor.Has<TransformComponent>()) floor.Add<TransformComponent>();
        ColliderComponent box; box.shape = ColliderShape::Box; box.size = { 100, 1, 100 }; box.offset = { 0, -0.5f, 0 };
        floor.Add<ColliderComponent>(box);
        body = scene.CreateEntity("Hero");
        if (!body.Has<TransformComponent>()) body.Add<TransformComponent>();
        body.Add<CharacterControllerComponent>().facing = facing;
        model = Animated(scene, clips, "Model");
        scene.SetParent(model, body);
        model.Add<RootMotionComponent>();
        GameSystems::RegisterBuiltIn(game, [this] { return in; });
    }
    void Go(int frames) { for (int i = 0; i < frames; ++i) Frame(game, scene, 1.0f / 60.0f); }
    XMFLOAT3 At() { return body.Get<TransformComponent>().position; }
};

static void ACharacterGoesAlong()
{
    {   // over the ground, through its controller; a model in centimetres that is turned round
        Hero h({ Along("lunge", 1.0f, 300.0f) });
        h.model.Get<AnimatorComponent>().mode = PlaybackMode::Once;
        h.model.Get<TransformComponent>().scale = { 0.01f, 0.01f, 0.01f };
        XMStoreFloat4(&h.model.Get<TransformComponent>().rotation, XMQuaternionRotationRollPitchYaw(0, XM_PI, 0));
        // (its skeleton is as small as before: the way counts by the bones)
        h.game.Start(h.scene);
        h.Go(90);
        CHECK(Near(h.At().z, -3.0f, 0.03f) && Near(h.At().x, 0.0f, 0.01f) && Near(h.At().y, 0.0f, 0.02f));
        CHECK(h.model.Get<TransformComponent>().position.z == 0.0f);                 // the body went, not the model from it
    }
    {   // a wall holds it back
        Hero h({ Along("lunge", 1.0f, 3.0f) });
        Entity wall = h.scene.CreateEntity("Wall");
        if (!wall.Has<TransformComponent>()) wall.Add<TransformComponent>();
        wall.Get<TransformComponent>().position = { 0, 0, 2 };
        ColliderComponent box; box.shape = ColliderShape::Box; box.size = { 10, 6, 1 };
        wall.Add<ColliderComponent>(box);
        h.game.Start(h.scene);
        h.Go(120);
        CHECK(h.At().z > 1.0f && h.At().z < 1.25f);
    }
    {   // it turns the body, and the look with it where the look is the body's
        for (const CharacterFacing facing : { CharacterFacing::Movement, CharacterFacing::Camera })
        {
            Hero h({ Clip("turn", 1.0f, [](float t) { return Pic{ { 0, 1, 0 }, t * XM_PIDIV2 }; }) }, facing);
            h.model.Get<AnimatorComponent>().mode = PlaybackMode::Once;
            h.game.Start(h.scene);
            h.Go(90);
            const CharacterRuntime& rt = h.body.Runtime<CharacterControllerComponent>();
            CHECK(Near(rt.heading, XM_PIDIV2, 0.01f) && Near(rt.yaw, facing == CharacterFacing::Camera ? XM_PIDIV2 : 0.0f, 0.01f));
        }
    }
    {   // walking by the keys, a lunge by its animation, in one character
        Hero h({ Still("walk", 1.0f), Along("lunge", 1.0f, 3.0f) });
        AnimationStatesComponent& s = h.model.Add<AnimationStatesComponent>();
        AnimationStates::AddState(s, "Walk").clips = { { "walk" } };
        AnimationState& lunge = AnimationStates::AddState(s, "Lunge");
        lunge.clips = { { "lunge" } }; lunge.loop = false;
        AnimationStates::AddValue(s, "Lunge!", AnimationValueKind::Signal);
        AnimationStates::AddValue(s, "Speed", AnimationValueKind::Number).source = AnimationSource::Speed;
        AnimationTransition go; go.from = "Walk"; go.to = "Lunge"; go.seconds = 0.0f; go.conditions = { { "Lunge!", AnimationTest::Fired } };
        AnimationTransition back; back.from = "Lunge"; back.to = "Walk"; back.seconds = 0.0f; back.moment = AnimationMoment::AtEnd;
        s.transitions = { go, back };
        h.game.Start(h.scene);
        h.in.moveX = 1.0f;                                       // to the right, 4 m/s
        h.Go(60);
        CHECK(Near(h.At().x, 4.0f, 0.2f) && Near(h.At().z, 0.0f, 0.01f));
        const float x = h.At().x;
        AnimationStates::Fire(h.model, "Lunge!");
        h.Go(45);
        // the lunge goes where the body looks (+X now), and only the lunge
        CHECK(Near(h.At().x - x, 3.0f * 43.0f / 60.0f, 0.2f) && Near(h.At().z, 0.0f, 0.02f));
        CHECK(Near(AnimationStates::Get(h.model, "Speed"), 4.0f, 0.05f));    // (what it means to go)
        h.in.moveX = 0.0f;
        h.Go(60);
        const float stood = h.At().x;
        h.Go(30);
        CHECK(Near(h.At().x, stood, 0.001f) && AnimationStates::Current(h.model) == "Walk");
    }
    {   // steered by the speed it means to go: whoever stands can begin to walk
        Hero h({ Still("idle", 1.0f), Along("walk", 1.0f, 2.0f) });
        AnimationStatesComponent& s = h.model.Add<AnimationStatesComponent>();
        AnimationState& move = AnimationStates::AddState(s, "Move");
        move.clips = { { "idle", 0.0f, false }, { "walk", 2.0f } }; move.blendBy = "Speed";
        AnimationStates::AddValue(s, "Speed", AnimationValueKind::Number).source = AnimationSource::Speed;
        h.game.Start(h.scene);
        h.Go(30);
        CHECK(Near(h.At().z, 0.0f, 0.001f));
        h.in.moveZ = 1.0f;
        h.Go(60);
        const float z = h.At().z;
        h.Go(60);
        CHECK(Near(h.At().z - z, 2.0f, 0.1f));                   // as fast as the animation walks, not as the controller would
        h.in.moveZ = 0.0f;
        h.Go(90);
        const float stood = h.At().z;
        h.Go(30);
        CHECK(Near(h.At().z, stood, 0.001f));
    }
}

static void WhatEventsDo()
{
    Scene scene;
    Entity body = scene.CreateEntity("Body");
    if (!body.Has<TransformComponent>()) body.Add<TransformComponent>();
    body.Add<CharacterControllerComponent>().gravity = 0.0f;
    Entity e = Animated(scene, { Still("wave", 1.0f) });
    scene.SetParent(e, body);
    Entity dust = scene.CreateEntity("Dust"), other = scene.CreateEntity("Other"), door = scene.CreateEntity("Door");
    for (Entity x : { dust, other, door }) if (!x.Has<TransformComponent>()) x.Add<TransformComponent>();
    for (Entity x : { dust, other })
    {
        ParticleEmitterComponent p;
        p.settings.spawnRate = 0.0f; p.settings.lifetimeMin = p.settings.lifetimeMax = 100.0f;
        x.Add<ParticleEmitterComponent>(p);
    }
    scene.SetParent(dust, body);                                 // (beside the model: found by the character it belongs to)
    KeyframesComponent opens; opens.playing = false;
    opens.tracks.push_back({ "transform.position", { { 0.0f, { 0, 0, 0, 0 } }, { 1.0f, { 0, 3, 0, 0 } } } });
    door.Add<KeyframesComponent>(opens);
    AnimationStatesComponent& s = e.Add<AnimationStatesComponent>();
    AnimationStates::AddState(s, "Wave").clips = { { "wave" } };
    AnimationStates::AddValue(s, "Waved", AnimationValueKind::Signal).keep = 10.0f;
    AnimationEvent puff = At("wave", 0.2f, "Puff"); puff.does = AnimationEventDoes::Particles; puff.amount = 7;
    AnimationEvent there = At("wave", 0.4f, "There"); there.does = AnimationEventDoes::Particles; there.amount = 3; there.target = scene.GetUuid(other);
    AnimationEvent tell = At("wave", 0.6f, "Tell"); tell.does = AnimationEventDoes::Signal; tell.signal = "Waved";
    AnimationEvent open = At("wave", 0.6f, "Open"); open.does = AnimationEventDoes::Keyframes; open.target = scene.GetUuid(door);
    AnimationEvent nobody = At("wave", 0.7f, "Nobody"); nobody.does = AnimationEventDoes::Particles; nobody.target = Uuid{ 12345 };
    e.Add<AnimationEventsComponent>().events = { puff, there, tell, open, nobody };

    const auto alive = [&](Entity x) { return ParticleSystem::AliveCount(x.Runtime<ParticleEmitterComponent>()); };
    // in the editor they are seen to happen, and do nothing
    for (int i = 0; i < 50; ++i) { AnimationSystem::Update(scene, 0.02f); ParticleSystem::Update(scene, 0.02f); }
    CHECK(alive(dust) == 0 && alive(other) == 0);
    AnimationStates::Restart(e);
    GameRuntime game;
    GameSystems::RegisterBuiltIn(game);
    game.Start(scene);
    CHECK(e.Runtime<AnimationEventsComponent>().happened.empty());
    const auto go = [&](int n) { for (int i = 0; i < n; ++i) { Frame(game, scene, 0.02f); ParticleSystem::Update(scene, 0.02f); } };
    go(15);
    CHECK(alive(dust) == 7 && alive(other) == 0);
    go(10);
    CHECK(alive(dust) == 7 && alive(other) == 3 && AnimationStates::Get(e, "Waved") == 0.0f);
    go(15);
    CHECK(AnimationStates::Get(e, "Waved") == 1.0f && door.Get<TransformComponent>().position.y > 0.0f);
    go(50);
    CHECK(alive(dust) == 14 && alive(other) == 6);               // those that live go on
    go(200);
    CHECK(Near(door.Get<TransformComponent>().position.y, 3.0f, 3.0f) && alive(dust) == 14 + 4 * 7);
    game.Stop(scene);
}

// ------------------------------------------------------------------ kept
struct NoAssets : IAssetBridge
{
    std::string NameMesh(const Mesh&) override { return {}; }
    std::string NameMaterial(const Material&) override { return {}; }
    std::string NameTexture(const RHI::ITexture&, TextureSlot) override { return {}; }
    std::string NameModelOfSkeleton(const Skeleton&) override { return {}; }
    std::shared_ptr<Mesh> ResolveMesh(const std::string&) override { return nullptr; }
    std::shared_ptr<Material> ResolveMaterial(const std::string&) override { return nullptr; }
    std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string&, TextureSlot) override { return nullptr; }
    std::shared_ptr<ModelAsset> ResolveModel(const std::string&) override { return nullptr; }
};

static void Kept()
{
    AnimationEventsComponent events;
    AnimationEvent foot = At("Horse|Walk", 0.123f, "Hoof"); foot.does = AnimationEventDoes::Particles; foot.amount = 25; foot.target = Uuid{ 9 };
    AnimationEvent tell = At("Horse|Walk", 1.0f, "Tell"); tell.does = AnimationEventDoes::Signal; tell.signal = "Go!";
    events.events = { foot, tell, At("Rest", 0.0f, "Only for code") };
    RootMotionComponent root; root.turn = false; root.bone = "Hips"; root.leaveOut = { "Horse|Walk" };
    std::vector<std::string> warnings;
    NoAssets bridge;
    ComponentLoadContext ctx(bridge, warnings);
    ctx.who = "'Horse'";
    const AnimationEventsComponent back = AnimationEventsJson::Read(ctx, AnimationEventsJson::Write(events));
    CHECK(warnings.empty() && back.events.size() == 3 && back.events[0].amount == 25 && back.events[0].target == Uuid{ 9 } && Near(back.events[0].at, 0.123f) && back.events[1].signal == "Go!");
    CHECK(AnimationEventsJson::Write(back).Dump() == AnimationEventsJson::Write(events).Dump());
    const RootMotionComponent r = RootMotionJson::Read(ctx, RootMotionJson::Write(root));
    CHECK(!r.turn && r.bone == "Hips" && r.leaveOut == root.leaveOut && RootMotionJson::Read(ctx, Json::Value::MakeObject()).turn);
    const Json::ParseResult wrong = Json::Parse(R"({ "events": [ 3, { "clip": "a", "at": 7, "does": "explode", "target": "x", "amount": 1e9 } ] })");
    const AnimationEventsComponent repaired = AnimationEventsJson::Read(ctx, wrong.value);
    CHECK(repaired.events.size() == 1 && repaired.events[0].at == 1.0f && repaired.events[0].does == AnimationEventDoes::Nothing && repaired.events[0].amount == AnimationEvent::kMostParticles && warnings.size() >= 4);

    // through a scene file, and copies
    Scene scene;
    Entity a = scene.CreateEntity("A"), b = scene.CreateEntity("B");
    a.Add<AnimationEventsComponent>(events); a.Add<RootMotionComponent>(root);
    a.Runtime<AnimationEventsComponent>().happened.push_back({ "x", "y", 0 });
    a.Runtime<RootMotionComponent>().step.weight = 1.0f;
    ComponentRegistry::Get().CopyComponents(scene, a.Id(), scene, b.Id());
    CHECK(b.Get<AnimationEventsComponent>().events.size() == 3 && b.Runtime<AnimationEventsComponent>().happened.empty() && b.Runtime<RootMotionComponent>().step.weight == 0.0f && b.Get<RootMotionComponent>().bone == "Hips");
    // a linked copy has the changes, but its own dust
    b.Get<AnimationEventsComponent>().events[0].target = Uuid{ 10 };
    a.Get<AnimationEventsComponent>().events[0].at = 0.5f;
    const ComponentType* type = ComponentRegistry::Get().FindByKey("animationEvents");
    CHECK(type && type->share && ComponentRegistry::Get().FindByKey("rootMotion"));
    type->share(scene, a.Id(), scene, b.Id());
    CHECK(b.Get<AnimationEventsComponent>().events[0].at == 0.5f && b.Get<AnimationEventsComponent>().events[0].target == Uuid{ 10 });
}

// ------------------------------------------------------------------ where the feet come down
static void Footfalls()
{
    for (const bool travels : { false, true })
    {
        auto s = std::make_shared<Skeleton>();
        Bone hips; hips.Name = "hips"; s->AddBone(hips);
        Bone floor; floor.Name = "floor"; s->AddBone(floor);
        for (int f = 0; f < 2; ++f)
        {
            Bone foot; foot.Name = f ? "right" : "left"; foot.ParentIndex = 0; s->AddBone(foot);
            Bone toe; toe.Name = f ? "right toe" : "left toe"; toe.ParentIndex = 2 + 2 * f; XMStoreFloat4x4(&toe.LocalTransform, XMMatrixTranslation(0, -0.03f, 0.15f)); s->AddBone(toe);
        }
        auto clip = std::make_shared<AnimationClip>("walk", 30.0f);
        std::vector<Keyframe> body, feet[2];
        for (int k = 0; k <= 60; ++k)
        {
            const float t = k / 60.0f;
            Keyframe b; b.TimeStamp = t * 30.0f; b.Translation = { 0, 1.0f, travels ? 1.4f * t : 0.0f };
            body.push_back(b);
            for (int f = 0; f < 2; ++f)
            {
                const float p = std::fmod(t + 0.2f + 0.5f * f, 1.0f);       // down in the first half: the left lands at 0.8, the right at 0.3
                Keyframe q; q.TimeStamp = b.TimeStamp;
                q.Translation = p < 0.5f ? XMFLOAT3{ 0.1f, -0.97f, 0.35f - 1.4f * p } : XMFLOAT3{ 0.1f, -0.97f + 0.3f * std::sin((p - 0.5f) * XM_2PI), -0.35f + 1.4f * (p - 0.5f) };
                feet[f].push_back(q);
            }
        }
        clip->AddBoneAnimation("hips", body); clip->AddBoneAnimation("left", feet[0]); clip->AddBoneAnimation("right", feet[1]);
        const std::vector<float> falls = AnimationSetup::FootfallsOf(*clip, *s, XMMatrixIdentity());
        CHECK(falls.size() == 2 && Near(falls[0], 0.3f, 0.04f) && Near(falls[1], 0.8f, 0.04f));
        CHECK(AnimationSetup::FootfallsOf(*clip, *s, XMMatrixScaling(0.01f, 0.01f, 0.01f)).size() == 2);
    }
    CHECK(AnimationSetup::FootfallsOf(*Still("idle", 1.0f), *Body(), XMMatrixIdentity()).empty());
}

int main()
{
    UseBuiltinComponents();
    const std::pair<const char*, std::function<void()>> tests[] = {
        { "once a pass", OncePerPass }, { "without states", WithoutStates }, { "who is heard", WhoIsHeard }, { "the way", TheWay }, { "picture and way", PictureAndWay },
        { "the picture stays", ThePictureStays }, { "something goes along", SomethingGoesAlong }, { "a character", ACharacterGoesAlong }, { "what events do", WhatEventsDo },
        { "kept", Kept }, { "footfalls", Footfalls } };
    for (const auto& [name, test] : tests)
    {
        const int before = g_failures;
        test();
        if (g_failures != before) std::printf("  ... in '%s'\n", name);
    }
    if (g_failures) { std::printf("%d FAILURES\n", g_failures); return 1; }
    std::printf("all animation event tests passed\n");
    return 0;
}
