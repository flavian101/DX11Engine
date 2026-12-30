// Animation states: the rules that choose the animation (AnimationStates.h), what plays because of them (AnimationStatePlayer.h), the states made
// from a model's clips (AnimationSetup.h). No GPU, no window.
//
//   * transitions: order, Any first, one a frame, conditions of every kind, the moments (end, a point, once and over and over), signals that
//     are used up or forgotten, nothing that restarts for ever, the first step
//   * the picture: a blend is a blend of the two, no jump when one is left in its middle, a clip that ended stays
//   * several clips by a number: in step, idle does not slow them down, feet that keep up with the ground
//   * editing: names stay unique and are followed, what plays goes on
//   * the system: beside an Animator, paused, without states, copies, saved and loaded
//   * the set-up: names, the speed of the feet
#include "game/BuiltinComponents.h"
#include "scene/AnimationSystem.h"
#include "scene/ComponentRegistry.h"
#include "scene/ComponentSerialization.h"
#include "scene/Scene.h"
#include "scene/SceneSerializer.h"
#include "scene/animation/AnimationSetup.h"
#include "scene/animation/AnimationStatePlayer.h"
#include "scene/animation/AnimationStates.h"
#include "scene/AnimationStatesJson.h"
#include <cmath>
#include <cstdio>
#include <functional>

using namespace DXEngine;
using namespace DirectX;

static int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)
static bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

// ------------------------------------------------------------------ a rig of one bone whose x says which clip is seen, and where it is
static std::shared_ptr<Skeleton> OneBone()
{
    auto skeleton = std::make_shared<Skeleton>();
    Bone root; root.Name = "root";
    skeleton->AddBone(root);
    return skeleton;
}

// 'seconds' long; the bone's x goes from x0 to x1
static std::shared_ptr<AnimationClip> Clip(const char* name, float seconds, float x0, float x1)
{
    auto clip = std::make_shared<AnimationClip>(name, seconds * 30.0f);
    Keyframe a, b;
    a.Translation.x = x0;
    b.TimeStamp = seconds * 30.0f; b.Translation.x = x1;
    clip->AddBoneAnimation("root", { a, b });
    return clip;
}

struct Rig
{
    std::shared_ptr<Skeleton> skeleton = OneBone();
    std::vector<std::shared_ptr<AnimationClip>> clips;
    AnimationStatesComponent states;

    AnimationState& State(const char* name, const char* clip, bool loop = true)
    {
        AnimationState& s = AnimationStates::AddState(states, name);
        s.clips = { { clip } };
        s.loop = loop;
        return s;
    }
    AnimationTransition& Way(const char* from, const char* to, std::vector<AnimationCondition> conditions, float seconds = 0.0f)
    {
        AnimationTransition t;
        t.from = from; t.to = to; t.seconds = seconds; t.conditions = std::move(conditions);
        states.transitions.push_back(t);
        return states.transitions.back();
    }
    AnimationStatePlayer& Player()
    {
        if (!states.runtime.player) states.runtime.player = std::make_shared<AnimationStatePlayer>();
        return *states.runtime.player;
    }
    void Step(float seconds = 0.1f) { Player().Update(states, states.runtime.values, skeleton, clips, seconds); }
    float X() { return Player().Shown().bones[0].translation.x; }
    const std::string& Now() { return Player().Current(); }
};

// Still, Go and Hit: pictures at x = 0, 10, 20
static Rig ThreeStates()
{
    Rig r;
    r.clips = { Clip("still", 1.0f, 0, 0), Clip("go", 1.0f, 10, 10), Clip("hit", 0.5f, 20, 20) };
    AnimationStates::AddValue(r.states, "Speed", AnimationValueKind::Number);
    AnimationStates::AddValue(r.states, "Up", AnimationValueKind::YesNo);
    AnimationStates::AddValue(r.states, "Hit!", AnimationValueKind::Signal);
    r.State("Still", "still");
    r.State("Go", "go");
    r.State("Hit", "hit", false);
    return r;
}

// ------------------------------------------------------------------ when it goes on
static void ConditionsDecide()
{
    Rig r = ThreeStates();
    r.Way("Still", "Go", { { "Speed", AnimationTest::Above, 1.0f }, { "Up", AnimationTest::IsNot } });
    r.Way("Go", "Still", { { "Speed", AnimationTest::Below, 0.5f } });
    r.Step();
    CHECK(r.Now() == "Still" && Near(r.X(), 0.0f));
    AnimationStates::SetNumber(r.states, "Speed", 2.0f);
    AnimationStates::SetYesNo(r.states, "Up", true);
    r.Step();
    CHECK(r.Now() == "Still");                                   // all of them, not one
    AnimationStates::SetYesNo(r.states, "Up", false);
    r.Step();
    CHECK(r.Now() == "Go" && Near(r.X(), 10.0f) && r.Player().LastTaken() == 0);
    AnimationStates::SetNumber(r.states, "Speed", 0.75f);        // between the two: it stays what it is
    r.Step();
    CHECK(r.Now() == "Go");
    AnimationStates::SetNumber(r.states, "Speed", 0.0f);
    r.Step();
    CHECK(r.Now() == "Still");

    // what is not there, or of another kind, is never true (and nothing breaks)
    CHECK(!AnimationStates::SetNumber(r.states, "Up", 1.0f) && !AnimationStates::SetNumber(r.states, "nothing", 1.0f) && !AnimationStates::Fire(r.states, "Speed"));
    CHECK(AnimationStates::SetNumber(r.states, "Speed", NAN) && AnimationStates::Get(r.states, "Speed") == 0.0f);
    CHECK(!AnimationStates::Holds({ "Up", AnimationTest::Below, 5.0f }, r.states.runtime.values));
    CHECK(!AnimationStates::Holds({ "nothing", AnimationTest::IsNot }, r.states.runtime.values));
}

static void OrderAndAny()
{
    Rig r = ThreeStates();
    r.Way("Still", "Go", { { "Up", AnimationTest::Is } });
    r.Way("Still", "Hit", { { "Up", AnimationTest::Is } });
    r.Step();
    AnimationStates::SetYesNo(r.states, "Up", true);
    r.Step();
    CHECK(r.Now() == "Go");                                      // the first of the list

    Rig q = ThreeStates();
    q.Way("Still", "Go", { { "Up", AnimationTest::Is } });
    q.Way("", "Hit", { { "Up", AnimationTest::Is } });
    q.Step();
    AnimationStates::SetYesNo(q.states, "Up", true);
    q.Step();
    CHECK(q.Now() == "Hit");                                     // Any comes first
    for (int i = 0; i < 3; ++i) q.Step();
    CHECK(q.Now() == "Hit" && Near(q.Player().Progress(), 0.6f)); // and does not start over in every frame while its condition holds

    // one a frame, however many are true: two that lead to each other take turns, they do not hang
    Rig w = ThreeStates();
    w.Way("Still", "Go", { { "Up", AnimationTest::Is } });
    w.Way("Go", "Still", { { "Up", AnimationTest::Is } });
    w.Step();
    AnimationStates::SetYesNo(w.states, "Up", true);
    w.Step(); CHECK(w.Now() == "Go");
    w.Step(); CHECK(w.Now() == "Still");

    // no condition and no moment: never
    Rig n = ThreeStates();
    n.Way("Still", "Go", {});
    n.Way("", "Hit", {});
    for (int i = 0; i < 20; ++i) n.Step();
    CHECK(n.Now() == "Still");
    CHECK(AnimationStates::Problems(n.states, n.clips).size() == 2);
}

static void TheFirstStepFollowsAtOnce()
{
    Rig r = ThreeStates();
    r.states.values[1].start = 1.0f;                             // begins in the air
    r.Way("Still", "Go", { { "Up", AnimationTest::Is } }, 0.5f);
    r.Way("Go", "Hit", { { "Up", AnimationTest::Is } }, 0.5f);
    r.Way("Hit", "Still", { { "Up", AnimationTest::Is } }, 0.5f);    // round and round: it must end
    r.Step(0.0f);
    CHECK(r.Now() == "Hit" && !r.Player().IsBlending() && Near(r.X(), 20.0f));

    Rig q = ThreeStates();
    q.states.start = "Go";
    q.Step();
    CHECK(q.Now() == "Go");
}

static void Signals()
{
    Rig r = ThreeStates();
    r.Way("Still", "Hit", { { "Hit!", AnimationTest::Fired } });
    AnimationTransition& back = r.Way("Hit", "Still", {});
    back.moment = AnimationMoment::AtEnd;
    r.Step();
    CHECK(AnimationStates::Fire(r.states, "Hit!") && AnimationStates::Get(r.states, "Hit!") == 1.0f);
    r.Step();
    CHECK(r.Now() == "Hit" && AnimationStates::Get(r.states, "Hit!") == 0.0f);       // used up
    for (int i = 0; i < 4; ++i) r.Step();
    CHECK(r.Now() == "Hit");
    r.Step();
    CHECK(r.Now() == "Still");                                   // 0.5 s: over
    for (int i = 0; i < 5; ++i) r.Step();
    CHECK(r.Now() == "Still");

    // one that nobody wants is forgotten (0.2 s) and does not go off later
    AnimationStates::GoTo(r.states, "Go", 0.0f);
    r.Step();
    AnimationStates::Fire(r.states, "Hit!");
    for (int i = 0; i < 4; ++i) r.Step();
    AnimationStates::GoTo(r.states, "Still", 0.0f);
    for (int i = 0; i < 4; ++i) r.Step();
    CHECK(r.Now() == "Still");
    // ... but one given a moment too early is still there
    AnimationStates::GoTo(r.states, "Go", 0.0f); r.Step();
    AnimationStates::Fire(r.states, "Hit!");
    AnimationStates::GoTo(r.states, "Still", 0.0f); r.Step();
    r.Step();
    CHECK(r.Now() == "Hit");

    // a signal is used up only by a transition that is taken
    Rig q = ThreeStates();
    q.Way("Still", "Go", { { "Hit!", AnimationTest::Fired }, { "Up", AnimationTest::Is } });
    q.Way("Still", "Hit", { { "Hit!", AnimationTest::Fired } });
    q.Step();
    AnimationStates::Fire(q.states, "Hit!");
    q.Step();
    CHECK(q.Now() == "Hit");

    // from Any to what plays: only when it may, and only with a signal
    Rig w = ThreeStates();
    AnimationTransition& again = w.Way("", "Hit", { { "Hit!", AnimationTest::Fired } });
    w.Step();
    const auto hitTwice = [&]
    {
        AnimationStates::Fire(w.states, "Hit!"); w.Step(); w.Step(); w.Step();
        AnimationStates::Fire(w.states, "Hit!"); w.Step();
        return w.Player().Progress();
    };
    CHECK(Near(hitTwice(), 0.6f));
    again.restarts = true;
    AnimationStates::Restart(w.states);
    CHECK(Near(hitTwice(), 0.0f));
}

static void Moments()
{
    // once: from the point on, and it stays true; the blend is over when the clip is
    Rig r = ThreeStates();
    r.states.start = "Hit";
    r.Way("Hit", "Still", {}, 0.2f).moment = AnimationMoment::AtEnd;
    r.Step(0.0f);
    r.Step(0.25f); CHECK(r.Now() == "Hit");
    r.Step(0.06f); CHECK(r.Now() == "Still" && r.Player().IsBlending());      // 0.3 of 0.5 s
    // one that plays slower ends later
    Rig slow = ThreeStates();
    slow.states.start = "Hit";
    AnimationStates::FindState(slow.states, "Hit")->speed = 0.5f;
    slow.Way("Hit", "Still", {}, 0.2f).moment = AnimationMoment::AtEnd;
    slow.Step(0.0f);
    slow.Step(0.75f); CHECK(slow.Now() == "Hit");
    slow.Step(0.06f); CHECK(slow.Now() == "Still");

    // again and again: in the step that passes the point, in every round, whatever the frame rate
    for (const float dt : { 0.013f, 0.1f, 0.33f })
    {
        Rig l = ThreeStates();
        AnimationTransition& t = l.Way("Still", "Go", { { "Up", AnimationTest::Is } });
        t.moment = AnimationMoment::AtPoint; t.point = 0.5f;
        l.Step(0.0f);
        int passed = 0;
        float time = 0.0f;
        while (time < 9.99f) { l.Step(dt); time += dt; passed += l.Player().MomentHere(t) ? 1 : 0; }
        CHECK(passed == static_cast<int>(std::floor(time - 0.5f)) + 1);
        // the condition comes true just after the point: not before the next time round
        Rig w = ThreeStates();
        w.states.transitions.push_back(t);
        w.Step(0.0f);
        time = 0.0f;
        while (time < 0.6f) { w.Step(dt); time += dt; }
        AnimationStates::SetYesNo(w.states, "Up", true);
        if (time < 1.4f) { w.Step(0.01f); CHECK(w.Now() == "Still"); time += 0.01f; }
        while (w.Now() == "Still" && time < 5.0f) { w.Step(dt); time += dt; }
        CHECK(time >= 1.5f && time < 1.5f + dt + 0.01f);
    }
}

// ------------------------------------------------------------------ what is seen
static void BlendsAndTheirInterruption()
{
    Rig r = ThreeStates();
    r.Way("Still", "Go", { { "Up", AnimationTest::Is } }, 1.0f);
    r.Way("Go", "Hit", { { "Speed", AnimationTest::Above, 0.5f } }, 1.0f);
    r.Step();
    AnimationStates::SetYesNo(r.states, "Up", true);
    r.Step();
    CHECK(r.Now() == "Go" && r.Player().Leaving() == "Still" && Near(r.X(), 0.0f));      // begins where it was
    for (int i = 0; i < 5; ++i) r.Step();
    CHECK(Near(r.X(), 5.0f, 0.01f) && Near(r.Player().BlendProgress(), 0.5f));
    // left in the middle: on from the picture on screen
    AnimationStates::SetNumber(r.states, "Speed", 1.0f);
    const float before = r.X();
    r.Step(0.001f);
    CHECK(r.Now() == "Hit" && std::fabs(r.X() - before) < 0.1f);
    float last = r.X();
    for (int i = 0; i < 10; ++i) { r.Step(); CHECK(r.X() >= last - 1e-4f && r.X() - last < 3.0f); last = r.X(); }
    CHECK(Near(r.X(), 20.0f) && !r.Player().IsBlending());

    // what is left goes on in its own way: its own speed and repeat, not those of the new one
    Rig q;
    q.clips = { Clip("walk", 1.0f, 0, 10), Clip("jump", 1.0f, 100, 100) };
    AnimationStates::AddValue(q.states, "Up", AnimationValueKind::YesNo);
    q.State("Walk", "walk");
    q.State("Jump", "jump", false).speed = 0.1f;
    q.Way("Walk", "Jump", { { "Up", AnimationTest::Is } }, 1000.0f);         // (so long that only the walk is seen)
    q.Step(0.0f);
    q.Step(0.75f);
    AnimationStates::SetYesNo(q.states, "Up", true);
    q.Step(0.05f);
    CHECK(q.Now() == "Jump" && Near(q.X(), 8.0f, 0.01f));
    q.Step(0.5f);
    CHECK(Near(q.X(), 3.0f, 0.05f));                             // it went round, and as fast as before
}

static void WhatEndedStays()
{
    Rig r;
    r.clips = { Clip("jump", 0.5f, 0, 10), Clip("still", 1.0f, 50, 50) };
    r.State("Jump", "jump", false);
    r.State("Still", "still");
    r.Step(0.0f);
    for (int i = 0; i < 10; ++i) r.Step();
    CHECK(Near(r.X(), 10.0f) && Near(r.Player().Progress(), 1.0f));
    // a blend INTO something short goes on after that has ended (it neither stops nor jumps)
    AnimationStates::GoTo(r.states, "Still", 0.0f); r.Step();
    AnimationStates::GoTo(r.states, "Jump", 2.0f); r.Step();
    for (int i = 0; i < 10; ++i) r.Step();
    CHECK(r.Player().IsBlending() && Near(r.X(), 30.0f, 0.1f));  // half of 50 and 10
    // to itself, with a blend: from what it showed to its beginning
    for (int i = 0; i < 11; ++i) r.Step();
    CHECK(Near(r.X(), 10.0f));
    AnimationStates::GoTo(r.states, "Jump", 0.2f); r.Step();
    CHECK(Near(r.X(), 10.0f, 0.01f));
    r.Step(0.1f);
    CHECK(Near(r.X(), 6.0f, 0.01f));                             // half of 10 and of 2

    // backwards
    r.states.states[0].speed = -1.0f;
    AnimationStates::GoTo(r.states, "Jump", 0.0f); r.Step();
    CHECK(Near(r.X(), 10.0f));
    r.Step(0.25f); CHECK(Near(r.X(), 5.0f));
    r.Step(1.0f);  CHECK(Near(r.X(), 0.0f));
}

static void ClipsThatAreNotThere()
{
    Rig r = ThreeStates();
    r.State("Nothing", "no such clip", false);
    r.Way("Nothing", "Go", {}).moment = AnimationMoment::AtEnd;
    r.Step();
    AnimationStates::GoTo(r.states, "Hit", 0.0f); r.Step();
    AnimationStates::GoTo(r.states, "Nothing", 0.0f); r.Step();
    CHECK(r.Now() == "Nothing" && Near(r.X(), 20.0f));           // the last picture stays, not the first clip of the model
    r.Step();
    CHECK(r.Now() == "Go");                                      // and nobody is stuck in it
    CHECK(AnimationStates::Problems(r.states, r.clips).size() == 1);
    // half of a blend is missing: the other half alone
    AnimationState& both = AnimationStates::AddState(r.states, "Both");
    both.clips = { { "gone", 0.0f }, { "go", 1.0f } };
    both.blendBy = "Speed";
    AnimationStates::GoTo(r.states, "Both", 0.0f); r.Step();
    CHECK(Near(r.X(), 10.0f));

    // a model with no clips, no skeleton, no states: nothing is shown, nothing breaks
    Rig none;
    none.Step();
    CHECK(!none.Player().HasPose());
    none.State("A", "a");
    none.Step();
    CHECK(!none.Player().HasPose() && none.Now() == "A");
    none.skeleton = nullptr;
    none.Step();
    CHECK(!none.Player().HasPose());
}

// ------------------------------------------------------------------ several clips, one number
static Rig Gaits(bool keepUp = false)
{
    Rig r;
    // where in its stride a clip is: x 0..1 (walk 1 s, run 0.5 s); idle: 4 s, x stays at 0
    r.clips = { Clip("idle", 4.0f, 0, 0), Clip("walk", 1.0f, 0, 1), Clip("run", 0.5f, 0, 1) };
    AnimationStates::AddValue(r.states, "Speed", AnimationValueKind::Number).smooth = 0.0f;
    AnimationState& move = AnimationStates::AddState(r.states, "Move");
    move.clips = { { "run", 6.0f, true }, { "idle", 0.0f, false }, { "walk", 2.0f, true } };     // (in any order)
    move.blendBy = "Speed";
    move.keepUp = keepUp;
    return r;
}

static void FeetInStep()
{
    using Player = AnimationStatePlayer;
    Rig r = Gaits();
    const AnimationState& move = r.states.states[0];
    const auto mix = [&](float v) { return Player::MixOf(move, v); };
    CHECK(mix(-1).a == 1 && mix(-1).b < 0 && mix(99).a == 0 && mix(99).b < 0);
    CHECK(mix(1).a == 1 && mix(1).b == 2 && Near(mix(1).weightB, 0.5f));
    CHECK(mix(2).a == 2 && Near(mix(2).weightB, 0.0f) && mix(5).a == 2 && mix(5).b == 0 && Near(mix(5).weightB, 0.75f));

    // half walk, half run: both at the same place of their stride, which takes 0.75 s
    AnimationStates::SetNumber(r.states, "Speed", 4.0f);
    r.Step(0.0f);
    for (int i = 0; i < 6; ++i) r.Step(0.05f);
    CHECK(Near(r.Player().Progress(), 0.3f / 0.75f) && Near(r.X(), 0.4f));
    // half idle, half walk: the walk is as quick as ever (4 s of idle do not slow it down)
    Rig q = Gaits();
    AnimationStates::SetNumber(q.states, "Speed", 1.0f);
    q.Step(0.0f);
    q.Step(0.5f);
    CHECK(Near(q.Player().Progress(), 0.5f) && Near(q.X(), 0.25f));
    // standing: idle at its own pace, and the time of the state is idle's
    Rig s = Gaits();
    s.Step(0.0f); s.Step(1.0f);
    CHECK(Near(s.Player().Progress(), 0.25f));

    // a change of the number is no jump of the stride
    AnimationStates::SetNumber(r.states, "Speed", 6.0f);
    const float phase = r.Player().Progress();
    r.Step(0.05f);
    CHECK(Near(r.Player().Progress(), phase + 0.1f));
}

static void FeetKeepUp()
{
    // the ground a stride covers a second is what the character goes: walk 2 m/s in 1 s (2 m), run 6 m/s in 0.5 s (3 m)
    const auto pace = [](float speed)
    {
        Rig r = Gaits(true);
        AnimationStates::SetNumber(r.states, "Speed", speed);
        r.Step(0.0f); r.Step(0.1f);
        return r.Player().Progress() / 0.1f;                     // strides a second
    };
    CHECK(Near(pace(2.0f), 1.0f) && Near(pace(6.0f), 2.0f));     // at the clips' own speeds: as they were made
    CHECK(Near(pace(4.0f), 4.0f / 2.5f));                        // between them the stride is 2.5 m
    CHECK(Near(pace(9.0f), 3.0f));                               // faster than the run: 1.5 times as quick
    CHECK(Near(pace(1.0f), 1.0f));                               // slower than the walk: half of idle, half as wide a step
    CHECK(Near(pace(60.0f), 4.0f));                              // but no blur
}

static void NumbersAreFollowed()
{
    // the blend follows the number in 'smooth' seconds, the same at every frame rate; conditions see it at once
    float reached[2];
    int k = 0;
    for (const int frames : { 5, 50 })
    {
        Rig r = Gaits();
        r.states.values[0].smooth = 0.1f;
        r.Step(0.0f);
        AnimationStates::SetNumber(r.states, "Speed", 10.0f);
        for (int i = 0; i < frames; ++i) r.Step(0.1f / frames);
        reached[k++] = AnimationStates::FindLive(r.states.runtime.values, "Speed")->smooth;
        CHECK(AnimationStates::Holds({ "Speed", AnimationTest::Above, 9.0f }, r.states.runtime.values));
    }
    CHECK(Near(reached[0], reached[1], 0.01f) && Near(reached[0], 10.0f * (1.0f - std::exp(-1.0f)), 0.01f));
    // the first value is where it is, not a way up from 0
    Rig q = Gaits();
    q.states.values[0].smooth = 1.0f;
    AnimationStates::SetNumber(q.states, "Speed", 6.0f);
    q.Step(0.0f);
    CHECK(Near(AnimationStates::FindLive(q.states.runtime.values, "Speed")->smooth, 6.0f));
}

// ------------------------------------------------------------------ editing
static void NamesAreFollowed()
{
    Rig r = ThreeStates();
    r.states.states[1].blendBy = "Speed";
    r.Way("Still", "Go", { { "Speed", AnimationTest::Above, 1.0f } }, 1.0f);
    r.Way("", "Hit", { { "Hit!", AnimationTest::Fired } });
    r.Step();
    AnimationStates::SetNumber(r.states, "Speed", 3.0f);
    r.Step(); r.Step();
    CHECK(AnimationStates::RenameState(r.states, "Go", "Hit") == "Hit 2");           // taken
    CHECK(AnimationStates::RenameState(r.states, "Hit 2", "Walk") == "Walk" && r.states.transitions[0].to == "Walk");
    CHECK(AnimationStates::RenameState(r.states, r.states.states[0].name, "Rest") == "Rest" && r.states.transitions[0].from == "Rest" && r.states.start == "Rest");
    CHECK(AnimationStates::RenameState(r.states, "Rest", "") == "Rest" && AnimationStates::RenameState(r.states, "nobody", "x") == "nobody");
    CHECK(AnimationStates::RenameValue(r.states, "Speed", "Pace") == "Pace" && r.states.transitions[0].conditions[0].value == "Pace" && r.states.states[1].blendBy == "Pace");
    const float x = r.X();
    r.Step(0.001f);
    CHECK(r.Now() == "Walk" && r.Player().IsBlending() && std::fabs(r.X() - x) < 0.1f);   // what plays goes on
    CHECK(AnimationStates::Get(r.states, "Pace") == 3.0f);

    // a value more: the others keep what they are. Another kind under the same name: a new one
    AnimationStates::AddValue(r.states, "Pace", AnimationValueKind::Number).start = 7.0f;
    CHECK(r.states.values.back().name == "Pace 2");
    r.Step(0.001f);
    CHECK(AnimationStates::Get(r.states, "Pace") == 3.0f && AnimationStates::Get(r.states, "Pace 2") == 7.0f);

    AnimationStates::RemoveValue(r.states, "Pace");
    CHECK(r.states.transitions[0].conditions.empty() && r.states.states[1].blendBy.empty());
    AnimationStates::RemoveState(r.states, r.states.states[1].name);                 // the one that plays
    CHECK(r.states.states.size() == 2 && r.states.transitions.size() == 1);
    r.Step();
    CHECK(r.Now() == "Rest" && !r.Player().IsBlending());
    AnimationStates::RemoveState(r.states, "Rest");
    CHECK(r.states.start == "Hit");
    AnimationStates::RemoveState(r.states, "Hit");
    CHECK(r.states.states.empty() && r.states.transitions.empty() && r.states.start.empty() && !AnimationStates::StartOf(r.states));
    r.Step();
    CHECK(!r.Player().HasPose());
}

static void OtherClipsAndBones()
{
    // the model was imported again: other clips, other bones. The state is found again by its name
    Rig r = ThreeStates();
    AnimationStates::GoTo(r.states, "Go", 0.0f);
    r.Step();
    r.clips = { Clip("go", 1.0f, 77, 77) };
    r.Step();
    CHECK(r.Now() == "Go" && Near(r.X(), 77.0f));
    auto two = std::make_shared<Skeleton>();
    Bone first; first.Name = "new root"; two->AddBone(first);
    Bone second; second.Name = "root"; second.ParentIndex = 0; two->AddBone(second);
    r.skeleton = two;
    r.Step();
    CHECK(r.Player().Shown().bones.size() == 2 && Near(r.Player().Shown().bones[1].translation.x, 77.0f));
}

// ------------------------------------------------------------------ beside an Animator
static void TheSystem()
{
    Scene scene;
    Rig r = ThreeStates();
    r.Way("Still", "Go", { { "Up", AnimationTest::Is } }, 0.0f);
    Entity e = scene.CreateEntity("Somebody");
    {
        AnimatorComponent a;
        a.skeleton = r.skeleton; a.clips = r.clips; a.clip = 2; a.time = 0.25f; a.mode = PlaybackMode::Once;
        e.Add<AnimatorComponent>(std::move(a));
        e.Add<AnimationStatesComponent>(r.states);
    }
    const auto x = [&](Entity who) { return who.Get<AnimatorComponent>().boneMatrices.at(0)._14; };      // (transposed: the translation is in the last column)
    AnimationSystem::Update(scene, 0.1f);
    CHECK(Near(x(e), 0.0f));                                     // the states' clip, not the Animator's own
    AnimationStates::SetYesNo(e.Get<AnimationStatesComponent>(), "Up", true);
    AnimationSystem::Update(scene, 0.1f);
    CHECK(Near(x(e), 10.0f) && AnimationStates::Current(e.Get<AnimationStatesComponent>()) == "Go");
    // what is saved of the Animator does not change because the states play
    CHECK(e.Get<AnimatorComponent>().clip == 2 && e.Get<AnimatorComponent>().time == 0.25f && e.Get<AnimatorComponent>().playing);

    // paused: nothing moves on and nothing is decided
    AnimationStates::Restart(e.Get<AnimationStatesComponent>());
    AnimationSystem::Pause(e.Get<AnimatorComponent>());
    AnimationSystem::Update(scene, 0.1f);
    AnimationStates::SetYesNo(e.Get<AnimationStatesComponent>(), "Up", true);
    AnimationSystem::Update(scene, 0.1f);
    CHECK(Near(x(e), 0.0f));
    AnimationSystem::Play(e.Get<AnimatorComponent>());
    AnimationSystem::Update(scene, 0.1f);
    CHECK(Near(x(e), 10.0f));

    // a copy begins at the start and plays on its own
    Entity copy = scene.CreateEntity("Copy");
    ComponentRegistry::Get().CopyComponents(scene, e.Id(), scene, copy.Id());
    CHECK(copy.Has<AnimationStatesComponent>() && !copy.Get<AnimationStatesComponent>().runtime.player && copy.Get<AnimationStatesComponent>().transitions.size() == 1);
    AnimationSystem::Update(scene, 0.1f);
    CHECK(Near(x(copy), 0.0f) && Near(x(e), 10.0f));

    // without the states: its own clip again, at its own time
    e.Remove<AnimationStatesComponent>();
    AnimationSystem::Update(scene, 0.0f);
    CHECK(Near(x(e), 20.0f) && Near(e.Get<AnimatorComponent>().time, 0.25f));
    // states that hold nothing leave the Animator alone; states without an Animator do nothing
    e.Add<AnimationStatesComponent>();
    scene.CreateEntity("Nobody").Add<AnimationStatesComponent>(r.states);
    AnimationSystem::Update(scene, 0.0f);
    CHECK(Near(x(e), 20.0f));
}

static void SharedByLinkedCopies()
{
    const ComponentType* type = ComponentRegistry::Get().FindByKey("animationStates");
    CHECK(type && type->share);
    Scene scene;
    Rig r = ThreeStates();
    AnimationStates::AddValue(r.states, "Near", AnimationValueKind::YesNo).source = AnimationSource::InTrigger;
    r.states.values.back().trigger = Uuid{ 1 };
    Entity a = scene.CreateEntity("A"), b = scene.CreateEntity("B");
    a.Add<AnimationStatesComponent>(r.states);
    type->share(scene, a.Id(), scene, b.Id());
    CHECK(b.Get<AnimationStatesComponent>().states.size() == 3 && b.Get<AnimationStatesComponent>().values.back().trigger == Uuid{ 1 });
    AnimationStatesComponent& own = b.Get<AnimationStatesComponent>();
    own.values.back().trigger = Uuid{ 2 };
    AnimationStates::SetNumber(own, "Speed", 5.0f);
    AnimationStates::GoTo(own, "Go", 0.0f);
    a.Get<AnimationStatesComponent>().states[0].speed = 3.0f;
    type->share(scene, a.Id(), scene, b.Id());
    const AnimationStatesComponent& now = b.Get<AnimationStatesComponent>();
    CHECK(now.states[0].speed == 3.0f && now.values.back().trigger == Uuid{ 2 });        // the change, but its own Trigger
    CHECK(AnimationStates::Get(now, "Speed") == 5.0f && now.runtime.player);             // and what it was doing
}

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

static void SavedAndLoaded()
{
    Rig r = ThreeStates();
    AnimationStatesComponent& s = r.states;
    s.start = "Go";
    s.values[0].source = AnimationSource::Speed; s.values[0].smooth = 0.3f; s.values[0].start = 1.5f;
    s.values[1].start = 1.0f; s.values[1].source = AnimationSource::InTrigger; s.values[1].trigger = Uuid{ 77 };
    s.values[2].keep = 0.5f; s.values[2].source = AnimationSource::Jumped;
    s.states[1].clips.push_back({ "still", 2.5f, false });
    s.states[1].blendBy = "Speed"; s.states[1].keepUp = true; s.states[1].speed = -1.5f; s.states[1].place = { 12.0f, -30.0f };
    AnimationTransition& t = r.Way("Still", "Go", { { "Speed", AnimationTest::Above, 2.0f }, { "Speed", AnimationTest::Below, 9.0f }, { "Up", AnimationTest::Is }, { "Up", AnimationTest::IsNot }, { "Hit!", AnimationTest::Fired } }, 0.4f);
    t.moment = AnimationMoment::AtPoint; t.point = 0.75f;
    r.Way("", "Hit", { { "Hit!", AnimationTest::Fired } }).restarts = true;
    r.Way("Hit", "Still", {}).moment = AnimationMoment::AtEnd;
    AnimationValue& key = AnimationStates::AddValue(s, "Key", AnimationValueKind::Signal);
    key.source = AnimationSource::Key; key.action = "Attack";

    const Json::Value written = AnimationStatesJson::Write(s);
    std::vector<std::string> warnings;
    NoAssets bridge;
    ComponentLoadContext ctx(bridge, warnings);
    ctx.who = "'Horse'";
    const AnimationStatesComponent back = AnimationStatesJson::Read(ctx, written);
    CHECK(warnings.empty());
    CHECK(AnimationStatesJson::Write(back).Dump() == written.Dump());
    CHECK(back.start == "Go" && back.values.size() == 4 && back.values[3].source == AnimationSource::Key && back.values[3].action == "Attack" && back.states.size() == 3 && back.transitions.size() == 3);
    CHECK(back.values[0].source == AnimationSource::Speed && Near(back.values[0].smooth, 0.3f) && back.values[1].trigger == Uuid{ 77 } && Near(back.values[2].keep, 0.5f));
    CHECK(back.states[1].clips.size() == 2 && !back.states[1].clips[1].inStep && back.states[1].keepUp && Near(back.states[1].speed, -1.5f) && Near(back.states[1].place.y, -30.0f) && !back.states[2].loop);
    CHECK(back.transitions[0].conditions.size() == 5 && back.transitions[0].conditions[1].test == AnimationTest::Below && Near(back.transitions[0].point, 0.75f));
    CHECK(back.transitions[1].from.empty() && back.transitions[1].restarts && back.transitions[2].moment == AnimationMoment::AtEnd);

    // what plays is not written: trying things out does not change the file
    r.Step(); AnimationStates::SetNumber(s, "Speed", 5.0f); r.Step();
    CHECK(AnimationStatesJson::Write(s).Dump() == written.Dump());

    // a file that is wrong: said, and the rest is kept
    const Json::ParseResult wrong = Json::Parse(R"({ "start": 5, "values": { "A": { "kind": "colour", "source": "onGround", "smooth": -4 }, "": {}, "B": 3 },
        "states": { "S": { "clips": [ { "clip": "x", "at": "far" }, 7 ], "speed": 1e9 } }, "transitions": [ 3, { "to": "S", "if": [ { "value": "A" }, 4 ] } ] })");
    CHECK(wrong.ok);
    const AnimationStatesComponent repaired = AnimationStatesJson::Read(ctx, wrong.value);
    CHECK(!warnings.empty() && repaired.values.size() == 1 && repaired.values[0].source == AnimationSource::Game && repaired.values[0].smooth == 0.0f);
    CHECK(repaired.states.size() == 1 && repaired.states[0].clips.size() == 2 && repaired.states[0].speed == 100.0f);
    CHECK(repaired.transitions.size() == 1 && repaired.transitions[0].conditions.size() == 2);       // (kept: without them it would be taken when it should not)

    // a condition that cannot be read never holds, whatever its value is
    const Json::ParseResult odd = Json::Parse(R"({ "values": { "N": {}, "Y": { "kind": "yesNo" }, "S": { "kind": "signal" } }, "states": { "A": {} }, "transitions": [ { "to": "A", "if": [
        { "value": "N", "above": "5" }, { "value": "N", "over": 5 }, { "value": "N", "below": null }, { "value": "Y", "is": "maybe" }, { "value": "S", "is": 1 } ] } ] })");
    CHECK(odd.ok);
    warnings.clear();
    AnimationStatesComponent never = AnimationStatesJson::Read(ctx, odd.value);
    CHECK(warnings.size() == 5 && never.values.size() == 3 && never.transitions.size() == 1 && never.transitions[0].conditions.size() == 5);
    AnimationStates::SyncValues(never, never.runtime.values);
    AnimationStates::SetNumber(never, "N", 100.0f); AnimationStates::SetYesNo(never, "Y", true); AnimationStates::Fire(never, "S");
    for (const AnimationCondition& c : never.transitions[0].conditions) CHECK(!AnimationStates::Holds(c, never.runtime.values));
}

// ------------------------------------------------------------------ an animation on a key
static void OnAKey()
{
    Rig r = ThreeStates();
    AnimationStatesComponent& s = r.states;
    AnimationStates::RemoveState(s, "Hit");
    r.clips.push_back(Clip("Rig|Death", 0.5f, 30, 30));
    const std::string hit = AnimationSetup::AddOnKey(s, "hit", "Attack");
    CHECK(hit == "hit" && AnimationStates::Problems(s, r.clips).empty());
    const AnimationValue* v = AnimationStates::FindValue(s, "Attack");
    CHECK(v && v->kind == AnimationValueKind::Signal && v->source == AnimationSource::Key && v->action == "Attack" && !AnimationStates::FindState(s, "hit")->loop);
    r.Step();
    CHECK(r.Now() == "Still");
    AnimationStates::Fire(s, "Attack"); r.Step(0.02f);
    CHECK(r.Now() == "hit");
    for (int i = 0; i < 10; ++i) r.Step();
    CHECK(r.Now() == "Still");                                           // played, and back by itself
    // the same again is what is there; other boxes are not covered
    const size_t states = s.states.size(), ways = s.transitions.size();
    CHECK(AnimationSetup::AddOnKey(s, "hit", "Attack") == hit && s.states.size() == states && s.transitions.size() == ways);
    const std::string held = AnimationSetup::AddOnKey(s, "go", "Block", AnimationSetup::OnKey::Held);
    for (const AnimationState& a : s.states) for (const AnimationState& b : s.states) CHECK(&a == &b || std::fabs(a.place.x - b.place.x) > 100.0f || std::fabs(a.place.y - b.place.y) > 50.0f);
    AnimationStates::SyncValues(s, s.runtime.values);
    AnimationStates::SetYesNo(s, "Block", true); r.Step();
    for (int i = 0; i < 30; ++i) r.Step();
    CHECK(r.Now() == held && AnimationStates::FindState(s, held)->loop);
    AnimationStates::Fire(s, "Attack"); r.Step(0.02f);                   // hits out of it, and holds it up again
    CHECK(r.Now() == "hit");
    for (int i = 0; i < 10; ++i) r.Step();
    CHECK(r.Now() == held);
    AnimationStates::SetYesNo(s, "Block", false); r.Step();
    CHECK(r.Now() == "Still");
    // who dies stays down
    const std::string dead = AnimationSetup::AddOnKey(s, "Rig|Death", "Death");
    AnimationStates::SyncValues(s, s.runtime.values);
    AnimationStates::Fire(s, "Death");
    for (int i = 0; i < 30; ++i) r.Step();
    CHECK(r.Now() == dead && AnimationStates::Problems(s, r.clips).empty());
    // one that waits for no action yet: said
    AnimationStates::FindValue(s, "Death")->action.clear();
    CHECK(AnimationStates::Problems(s, r.clips).size() == 1);
    // nothing there at all
    AnimationStatesComponent none;
    CHECK(AnimationSetup::AddOnKey(none, "hit", "Attack") == "hit" && none.states.size() == 1 && none.transitions.size() == 1);
}

// ------------------------------------------------------------------ made from a model's clips
static void WhichClipIsTheWalk()
{
    const auto clips = [](std::initializer_list<const char*> names)
    {
        std::vector<std::shared_ptr<AnimationClip>> out;
        for (const char* n : names) out.push_back(Clip(n, 1.0f, 0, 0));
        return out;
    };
    // the horse of the engine's samples, spelt as it is in its file
    const auto horse = clips({ "Skeleton|1 Ilde", "Skeleton|2 Ilde", "Skeleton|4 Attack_1", "Skeleton|Death", "Skeleton|Fallen", "Skeleton|Falling", "Skeleton|Gallop_L",
                               "Skeleton|Gallop", "Skeleton|Jump_Land", "Skeleton|Jump_Run", "Skeleton|Jump", "Skeleton|Run_Stop", "Skeleton|S.Jump", "Skeleton|Walk_L", "Skeleton|Walk" });
    const AnimationSetup::Character c = AnimationSetup::FindCharacter(horse);
    CHECK(c.idle == 0 && c.walk == 14 && c.run == 7 && c.jump == 10 && c.fall == 5 && c.land == 8);
    // other people's ways of writing it
    const AnimationSetup::Character d = AnimationSetup::FindCharacter(clips({ "mixamo.com|WalkBackward", "Armature|walkCycle", "RunFast", "Idle_Loop", "Idle to Walk", "JumpStart", "FallLoop" }));
    CHECK(d.idle == 3 && d.walk == 1 && d.run == 2 && d.jump == 5 && d.fall == 6 && d.land == -1);
    const AnimationSetup::Character n = AnimationSetup::FindCharacter(clips({ "Trunk", "Sidewalk1", "Stallion" }));
    CHECK(n.idle < 0 && n.walk < 0 && n.run < 0 && n.jump < 0 && n.fall < 0 && n.land < 0);
    CHECK(AnimationSetup::Readable("Skeleton|7 Jump_Land") == "Jump Land" && AnimationSetup::Readable("Take 001") == "Take 001" && AnimationSetup::Readable("12") == "12");

    // everything that is made works: nothing to complain about, whatever there is
    for (int without = 0; without < 64; ++without)
    {
        AnimationSetup::Character some = c;
        int* all[] = { &some.idle, &some.walk, &some.run, &some.jump, &some.fall, &some.land };
        for (int i = 0; i < 6; ++i) if (without & (1 << i)) *all[i] = -1;
        const AnimationStatesComponent made = AnimationSetup::ForCharacter(horse, some, nullptr, XMMatrixIdentity());
        CHECK(!made.states.empty() && AnimationStates::Problems(made, horse).empty());
        // and it never ends in a state it cannot leave: somebody jumps, comes down, and is on the ground again
        Rig r;
        r.clips = horse;
        r.states = made;
        r.Step();
        const std::string ground = r.Now();
        const auto say = [&](float up, bool on, float air)
        {
            AnimationStates::SetNumber(r.states, "Up", up); AnimationStates::SetYesNo(r.states, "On the ground", on); AnimationStates::SetNumber(r.states, "In the air", air);
        };
        say(5.0f, false, 0.01f); r.Step(0.016f);
        if (some.jump >= 0) CHECK(r.Now() == "Jump" || some.idle + some.walk + some.run == -3);
        for (int i = 0; i < 30; ++i) { say(-1.0f, false, 0.1f * i); r.Step(); }
        if (some.fall >= 0 && some.idle + some.walk + some.run != -3) CHECK(r.Now() == "Fall");
        say(0.0f, true, 0.0f);
        for (int i = 0; i < 30; ++i) r.Step();
        CHECK(r.Now() == ground);
        // a step down is no fall
        say(-0.5f, false, 0.05f); r.Step();
        CHECK(r.Now() == ground);
    }
    CHECK(AnimationSetup::ForCharacter({}, {}, nullptr, XMMatrixIdentity()).states.empty());
}

// Two legs that take turns: down and going back with the ground at 'speed', then up and forward. 'travels': the hips go forward and the feet stand still.
// What a review found: rules that contradict each other, a speed that changes while a moment is waited for, a state with nothing to show.
static void WhatWentWrongOnce()
{
    // dead AND falling, both from Any: the first of the list wins, and it is seen. (They took turns in every frame, and the picture froze.)
    Rig r = ThreeStates();
    AnimationStates::AddValue(r.states, "Dead", AnimationValueKind::YesNo);
    r.Way("", "Hit", { { "Dead", AnimationTest::Is } }, 0.2f);
    r.Way("", "Go", { { "Up", AnimationTest::Is } }, 0.2f);
    r.Step();
    AnimationStates::SetYesNo(r.states, "Up", true);
    r.Step();
    CHECK(r.Now() == "Go");
    AnimationStates::SetYesNo(r.states, "Dead", true);
    for (int i = 0; i < 5; ++i) { r.Step(); CHECK(r.Now() == "Hit"); }
    CHECK(Near(r.X(), 20.0f) && !r.Player().IsBlending());
    AnimationStates::SetYesNo(r.states, "Dead", false);
    r.Step();
    CHECK(r.Now() == "Go");

    // the end comes nearer while the clip gets shorter: it is passed all the same
    for (int start = 0; start < 20; ++start)
    {
        Rig w;
        w.clips = { Clip("walk", 1.0f, 0, 0), Clip("run", 0.5f, 5, 5), Clip("other", 1.0f, 9, 9) };
        AnimationStates::AddValue(w.states, "Speed", AnimationValueKind::Number).smooth = 0.0f;
        AnimationState& move = AnimationStates::AddState(w.states, "Move");
        move.clips = { { "walk", 2.0f }, { "run", 6.0f } };
        move.blendBy = "Speed";
        w.State("Other", "other");
        w.Way("Move", "Other", {}, 0.2f).moment = AnimationMoment::AtEnd;
        AnimationStates::SyncValues(w.states, w.states.runtime.values);
        AnimationStates::SetNumber(w.states, "Speed", 2.0f);
        for (int i = 0; i < 1 + start * 2; ++i) w.Step(0.02f);
        AnimationStates::SetNumber(w.states, "Speed", 6.0f);
        for (int i = 0; i < 17 && w.Now() == "Move"; ++i) w.Step(0.02f);
        CHECK(w.Now() == "Other");                               // at 0.6 of the run at the latest, not a round later
    }

    // out of a state that has nothing to show: blended from the picture that is there, not cut
    Rig n = ThreeStates();
    n.State("Nothing", "no such clip");
    n.Step();
    AnimationStates::GoTo(n.states, "Go", 0.0f); n.Step();
    AnimationStates::GoTo(n.states, "Nothing", 0.0f); n.Step();
    AnimationStates::GoTo(n.states, "Still", 0.4f); n.Step();
    CHECK(Near(n.X(), 10.0f, 0.01f));
    n.Step();
    CHECK(n.X() > 5.0f && n.X() < 10.0f);
    // and out of one that is taken away in the middle of it
    const float was = n.X();
    AnimationStates::GoTo(n.states, "Hit", 0.4f); n.Step(); n.Step();
    AnimationStates::GoTo(n.states, "Go", 0.0f); n.Step();
    AnimationStates::GoTo(n.states, "Still", 0.4f); n.Step(); n.Step();
    const float before = n.X();
    AnimationStates::RemoveState(n.states, "Go");
    n.Step(0.01f);
    CHECK(was > 0.0f && before > 0.0f && std::fabs(n.X() - before) < 1.5f);

    // the Animator plays backwards, and so does what its states show
    Rig b;
    b.clips = { Clip("move", 1.0f, 0, 10) };
    b.State("Move", "move");
    b.Player().Update(b.states, b.states.runtime.values, b.skeleton, b.clips, 0.1f, 1.0f);
    b.Player().Update(b.states, b.states.runtime.values, b.skeleton, b.clips, 0.3f, 1.0f);
    CHECK(Near(b.X(), 3.0f, 0.05f));
    b.Player().Update(b.states, b.states.runtime.values, b.skeleton, b.clips, 0.1f, -1.0f);
    CHECK(Near(b.X(), 2.0f, 0.05f));
    b.states.states[0].speed = -1.0f;
    b.Player().Update(b.states, b.states.runtime.values, b.skeleton, b.clips, 0.1f, -1.0f);
    CHECK(Near(b.X(), 3.0f, 0.05f));

    // the same for the one that keeps its own time (standing, beside a walk)
    for (const bool loop : { true, false })
    {
        Rig o;
        o.clips = { Clip("stand", 4.0f, 0, 40), Clip("walk", 1.0f, 0, 0) };
        AnimationStates::AddValue(o.states, "Speed", AnimationValueKind::Number);
        AnimationState& stands = AnimationStates::AddState(o.states, "Move");
        stands.clips = { { "stand", 0.0f, false }, { "walk", 2.0f } };
        stands.blendBy = "Speed"; stands.loop = loop;
        const auto step = [&](float seconds, float speed) { o.Player().Update(o.states, o.states.runtime.values, o.skeleton, o.clips, seconds, speed); return o.X(); };
        step(0.1f, 1.0f);
        CHECK(Near(step(1.0f, 1.0f), 10.0f, 0.05f));
        CHECK(Near(step(0.1f, -1.0f), 9.0f, 0.05f));
        CHECK(Near(step(0.1f, 1.0f), 10.0f, 0.05f));
        if (!loop)
        {
            CHECK(Near(step(60.0f, 1.0f), 40.0f, 0.05f));        // over: its last picture
            CHECK(Near(step(1.0f, -1.0f), 30.0f, 0.05f));        // and back from there
        }
        AnimationStates::Restart(o.states);                      // entered backwards: from its end
        step(0.1f, -1.0f);
        CHECK(Near(step(1.0f, -1.0f), 30.0f, 0.05f));
    }

    // a model with a walk and no standing: who does not move does not step on the spot
    Rig k;
    k.clips = { Clip("walk", 1.0f, 0, 10), Clip("run", 1.0f, 0, 10) };
    AnimationStates::AddValue(k.states, "Speed", AnimationValueKind::Number);
    AnimationState& legs = AnimationStates::AddState(k.states, "Move");
    legs.clips = { { "walk", 2.0f }, { "run", 6.0f } };
    legs.blendBy = "Speed"; legs.keepUp = true;
    k.Step();
    const float stands = k.X();
    for (int i = 0; i < 7; ++i) k.Step();
    CHECK(k.X() == stands);

}

// Renamed on one linked copy: the others keep the Trigger they had chosen
static void RenamedByLinkedCopies()
{
    const ComponentType* type = ComponentRegistry::Get().FindByKey("animationStates");
    Scene scene;
    Entity a = scene.CreateEntity("A"), b = scene.CreateEntity("B");
    AnimationStatesComponent& s = a.Add<AnimationStatesComponent>();
    for (int i = 0; i < 3; ++i)
    {
        AnimationValue& v = AnimationStates::AddValue(s, "Near " + std::to_string(i), AnimationValueKind::YesNo);
        v.source = AnimationSource::InTrigger;
        v.trigger = Uuid{ static_cast<uint64_t>(10 + i) };
    }
    type->share(scene, a.Id(), scene, b.Id());
    for (int i = 0; i < 3; ++i) b.Get<AnimationStatesComponent>().values[i].trigger = Uuid{ static_cast<uint64_t>(20 + i) };
    AnimationStates::RenameValue(a.Get<AnimationStatesComponent>(), "Near 1", "Visitor");
    type->share(scene, a.Id(), scene, b.Id());
    const auto& now = b.Get<AnimationStatesComponent>().values;
    CHECK(now[1].name == "Visitor");
    for (int i = 0; i < 3; ++i) CHECK(now[i].trigger == Uuid{ static_cast<uint64_t>(20 + i) });
    // one more, in front: the others are found by their names, it has the Trigger it came with
    AnimationValue more = a.Get<AnimationStatesComponent>().values[0];
    more.name = "More"; more.trigger = Uuid{ 99 };
    a.Get<AnimationStatesComponent>().values.insert(a.Get<AnimationStatesComponent>().values.begin(), more);
    type->share(scene, a.Id(), scene, b.Id());
    const auto& then = b.Get<AnimationStatesComponent>().values;
    CHECK(then[0].trigger == Uuid{ 99 } && then[1].trigger == Uuid{ 20 } && then[3].trigger == Uuid{ 22 });
}

static void HowFastTheFeetGo()
{
    for (const float speed : { 1.4f, 6.0f })
        for (const bool travels : { false, true })
        {
            auto skeleton = std::make_shared<Skeleton>();
            Bone hips; hips.Name = "hips"; skeleton->AddBone(hips);
            Bone floor; floor.Name = "floor"; skeleton->AddBone(floor);      // many rigs have one between the feet, lower than any: it is no foot
            for (const char* n : { "left", "right" }) { Bone foot; foot.Name = n; foot.ParentIndex = 0; skeleton->AddBone(foot); }
            auto clip = std::make_shared<AnimationClip>("walk", 30.0f);
            std::vector<Keyframe> body, ground, feet[2];
            const float half = speed * 0.5f * 0.5f;              // half a stride: a foot is down for half a second
            for (int k = 0; k <= 60; ++k)
            {
                const float t = k / 60.0f;
                Keyframe b; b.TimeStamp = t * 30.0f; b.Translation = { 0.0f, 1.0f, travels ? speed * t : 0.0f };
                body.push_back(b);
                b.Translation.y = -0.05f;
                ground.push_back(b);
                for (int f = 0; f < 2; ++f)
                {
                    const float p = std::fmod(t + 0.5f * f, 1.0f);
                    Keyframe q; q.TimeStamp = b.TimeStamp;
                    q.Translation = p < 0.5f ? XMFLOAT3{ 0.1f, -1.0f, half - speed * p } : XMFLOAT3{ 0.1f, -1.0f + 0.3f * std::sin((p - 0.5f) * XM_2PI), -half + speed * (p - 0.5f) };
                    feet[f].push_back(q);
                }
            }
            clip->AddBoneAnimation("hips", body);
            clip->AddBoneAnimation("floor", ground);
            clip->AddBoneAnimation("left", feet[0]);
            clip->AddBoneAnimation("right", feet[1]);
            const AnimationSetup::Ground g = AnimationSetup::GroundOf(*clip, *skeleton, XMMatrixIdentity());
            CHECK(Near(g.speed, speed, speed * 0.03f));
            CHECK(travels ? Near(g.travels, speed, 0.05f * speed) : g.travels == 0.0f);
            // a model in centimetres that lies on its back
            const AnimationSetup::Ground small = AnimationSetup::GroundOf(*clip, *skeleton, XMMatrixScaling(0.01f, 0.01f, 0.01f) * XMMatrixTranslation(5, 5, 5));
            CHECK(Near(small.speed, speed * 0.01f, speed * 0.0003f));
        }
    // somebody who stands
    Rig r = ThreeStates();
    CHECK(AnimationSetup::GroundOf(*r.clips[0], *r.skeleton, XMMatrixIdentity()).speed == 0.0f);
}

int main()
{
    UseBuiltinComponents();
    const std::pair<const char*, std::function<void()>> tests[] = {
        { "conditions", ConditionsDecide }, { "order and Any", OrderAndAny }, { "first step", TheFirstStepFollowsAtOnce }, { "signals", Signals }, { "moments", Moments },
        { "blends", BlendsAndTheirInterruption }, { "what ended", WhatEndedStays }, { "missing clips", ClipsThatAreNotThere }, { "in step", FeetInStep },
        { "keep up", FeetKeepUp }, { "followed", NumbersAreFollowed }, { "names", NamesAreFollowed }, { "other clips", OtherClipsAndBones }, { "system", TheSystem },
        { "linked", SharedByLinkedCopies }, { "found by a review", WhatWentWrongOnce }, { "renamed, linked", RenamedByLinkedCopies }, { "saved", SavedAndLoaded }, { "on a key", OnAKey }, { "set-up", WhichClipIsTheWalk }, { "feet", HowFastTheFeetGo } };
    for (const auto& [name, test] : tests)
    {
        const int before = g_failures;
        test();
        if (g_failures != before) std::printf("  ... in '%s'\n", name);
    }
    if (g_failures) { std::printf("%d FAILURES\n", g_failures); return 1; }
    std::printf("all animation state tests passed\n");
    return 0;
}
