// What falls and is pushed (PhysicsWorld::Step): the same at any frame rate, stacks that stand, rolling over the borders of ground, thin walls,
// locked ways, lifts that carry, a character that pushes, stands and rides. No scene, no window, no GPU.
#include "physics/PhysicsWorld.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }
static constexpr float kFrame = 1.0f / 60.0f;
using Falls = PhysicsWorld::Falls;

static PhysicsWorld::Body Floor(PhysicsWorld& w) { return w.Add({ .shape = PhysicsShapes::Box({ 50, 0.5f, 50 }), .position = { 0, -0.5f, 0 } }); }
static PhysicsWorld::Body Crate(PhysicsWorld& w, const XMFLOAT3& at, float half = 0.5f, const Falls& falls = {}, float friction = 0.5f)
{
    return w.Add({ .shape = PhysicsShapes::Box({ half, half, half }), .position = at, .friction = friction, .falls = falls });
}
static void Run(PhysicsWorld& w, float seconds, float dt = kFrame)
{
    for (int i = 0; i < static_cast<int>(std::lround(seconds / dt)); ++i) { w.FinishMoves(); w.Step(dt); }
}
static float Tilt(const BodyState& s)                             // degrees its up is off the world's
{
    XMFLOAT3 up;
    XMStoreFloat3(&up, XMVector3Rotate(XMVectorSet(0, 1, 0, 0), XMLoadFloat4(&s.rotation)));
    return XMConvertToDegrees(std::acos(std::clamp(up.y, -1.0f, 1.0f)));
}

// Falls as fast as things do, is shown where it is at that very moment, comes to rest and then costs nothing
static void TestFallAndRest()
{
    for (const float fps : { 20.0f, 60.0f, 144.0f, 1000.0f })
    {
        PhysicsWorld w;
        Floor(w);
        const PhysicsWorld::Body b = Crate(w, { 0, 10, 0 }, 0.5f, { .damping = 0.0f });
        float worst = 0.0f, before = 10.0f, uneven = 0.0f, stepBefore = 0.0f;
        for (int i = 1; i <= static_cast<int>(fps); ++i)
        {
            w.FinishMoves();
            w.Step(1.0f / fps);
            const float t = i / fps, y = w.StateOf(b).position.y;
            worst = std::max(worst, std::fabs(y - (10.0f - 0.5f * 9.81f * t * t)));
            if (i > 2) uneven = std::max(uneven, std::fabs((before - y) - stepBefore) - 9.81f / fps * kFrame - 9.81f / (fps * fps));
            stepBefore = before - y;
            before = y;
        }
        std::printf("  at %4.0f frames a second: at most %.3f m off a free fall\n", fps, worst);
        CHECK(worst < 0.1f);                                       // (steps of a 60th are a little ahead of the sums)
        CHECK(uneven < 1e-3f);                                     // no jerks between steps
        CHECK(w.AnyMoving() && w.StateOf(b).velocity.y < -9.0f);
        Run(w, 3.0f, 1.0f / fps);
        const BodyState s = w.StateOf(b);
        CHECK(Near(s.position.y, 0.5f, 0.02f) && Tilt(s) < 0.1f && s.resting && !w.AnyMoving() && s.velocity.y == 0.0f);
    }
}

static void TestKinds()
{
    PhysicsWorld w;
    Floor(w);
    const PhysicsWorld::Body still = w.Add({ .shape = PhysicsShapes::Box({ 0.5f, 0.5f, 0.5f }), .position = { -10, 5, 0 } });
    const PhysicsWorld::Body feather = Crate(w, { -5, 5, 0 }, 0.5f, { .gravity = 0.0f });
    const PhysicsWorld::Body balloon = Crate(w, { 0, 5, 0 }, 0.5f, { .gravity = -0.2f });
    const PhysicsWorld::Body slider = Crate(w, { 5, 5, 0 }, 0.5f, { .lockMove = { false, true, false }, .lockTurn = { true, true, true } });
    const PhysicsWorld::Body held = Crate(w, { 10, 5, 0 }, 0.5f, { .lockMove = { true, true, true }, .lockTurn = { true, true, true } });
    const PhysicsWorld::Body exact = w.Add({ .shape = PhysicsShapes::Triangles({ { 0, 0, 0 }, { 0, 0, 1 }, { 1, 0, 0 } }), .position = { 15, 5, 0 }, .falls = Falls{} });
    w.Push(slider, { 100, 100, 0 });
    Run(w, 1.0f);
    CHECK(w.StateOf(still).position.y == 5.0f && w.StateOf(feather).position.y == 5.0f && w.StateOf(balloon).position.y > 5.8f);
    CHECK(w.StateOf(slider).position.y == 5.0f && w.StateOf(slider).position.x > 5.2f && Tilt(w.StateOf(slider)) < 0.01f);
    CHECK(w.StateOf(held).position.y == 5.0f && w.StateOf(held).resting && w.StateOf(exact).position.y == 5.0f);       // these stand still

    // a push of its mass sets it going a metre a second; its mass from its size: a metre of light wood
    PhysicsWorld v;
    const PhysicsWorld::Body light = Crate(v, { 0, 0, 0 }, 0.5f, { .mass = 10.0f, .gravity = 0.0f, .damping = 0.0f });
    const PhysicsWorld::Body sized = Crate(v, { 5, 0, 0 }, 0.5f, { .gravity = 0.0f, .damping = 0.0f });
    v.Push(light, { 10, 0, 0 });
    v.Push(sized, { 0, 0, PhysicsWorld::kDensity });
    Run(v, 1.0f);
    CHECK(Near(v.StateOf(light).position.x, 1.0f, 0.02f) && Near(v.StateOf(sized).position.z, 1.0f, 0.02f));
    v.PlaceBody(light, { 3, 4, 5 }, { 0, 0, 0, 1 });
    CHECK(v.StateOf(light).position.y == 4.0f && v.StateOf(light).velocity.x == 0.0f);

    // through a thin wall, or not
    for (const bool fast : { false, true })
    {
        PhysicsWorld t;
        t.Add({ .shape = PhysicsShapes::Box({ 5, 5, 0.01f }), .position = { 0, 0, 5.1f } });
        const PhysicsWorld::Body bullet = Crate(t, { 0, 0, 0 }, 0.05f, { .mass = 1.0f, .gravity = 0.0f, .fast = fast });
        t.Push(bullet, { 0, 0, 200 });
        Run(t, 0.5f);
        CHECK((t.StateOf(bullet).position.z > 6.0f) == !fast);
    }

    // several shapes as one, and one that is in something else
    PhysicsWorld c;
    Floor(c);
    const PhysicsShapePtr dumbbell = PhysicsShapes::Together({ { PhysicsShapes::Box({ 0.5f, 0.5f, 0.5f }), { -2, 0, 0 } }, { PhysicsShapes::Box({ 0.5f, 0.5f, 0.5f }), { 2, 0, 0 } } });
    CHECK(dumbbell && !PhysicsShapes::Together({}) && Near(PhysicsShapes::Reach(*dumbbell), std::sqrt(2.5f * 2.5f + 0.5f), 0.1f));
    const PhysicsWorld::Body both = c.Add({ .shape = dumbbell, .position = { 0, 1, 0 }, .falls = Falls{} });
    CHECK(!c.Overlaps(both));
    Run(c, 2.0f);
    CHECK(Near(c.StateOf(both).position.y, 0.5f, 0.02f) && Tilt(c.StateOf(both)) < 0.1f);
    PhysicsHit hit;
    CHECK(c.Raycast({ -2, 5, 0 }, { 0, -1, 0 }, 10, hit) && Near(hit.distance, 4.0f, 0.03f) && c.Raycast({ 0, 5, 0 }, { 0, -1, 0 }, 10, hit) && Near(hit.distance, 5.0f, 0.03f));
    CHECK(c.Overlaps(Crate(c, { 2, 1, 0 })));
}

// The one the plan asks for: ten boxes stand for a minute
static void TestStacks()
{
    for (const float fps : { 60.0f, 144.0f })
    {
        PhysicsWorld w;
        Floor(w);
        std::vector<PhysicsWorld::Body> stack;
        for (int i = 0; i < 10; ++i) stack.push_back(Crate(w, { 0, 0.5f + i * 1.01f, 0 }));
        Run(w, 60.0f, 1.0f / fps);
        float off = 0.0f, tilt = 0.0f;
        for (int i = 0; i < 10; ++i)
        {
            const BodyState s = w.StateOf(stack[i]);
            off = std::max({ off, std::fabs(s.position.x), std::fabs(s.position.z), std::fabs(s.position.y - 0.5f - i) });
            tilt = std::max(tilt, Tilt(s));
        }
        std::printf("  ten boxes after a minute at %.0f frames a second: at most %.3f m from where they were, %.2f degrees\n", fps, off, tilt);
        CHECK(off < 0.2f && tilt < 1.0f && !w.AnyMoving());
        w.Remove(stack[4]);                                                  // what stood on it falls down
        CHECK(w.BodyCount() == 10);
        Run(w, 3.0f);
        CHECK(Near(w.StateOf(stack[9]).position.y, 8.5f, 0.2f));
    }
    // a pile of stones comes to rest
    PhysicsWorld w;
    Floor(w);
    std::mt19937 random(3);
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    for (int i = 0; i < 40; ++i)
    {
        std::vector<XMFLOAT3> points;
        for (int p = 0; p < 24; ++p) points.push_back({ unit(random) * 0.5f, unit(random) * 0.35f, unit(random) * 0.45f });
        w.Add({ .shape = PhysicsShapes::Hull(points), .position = { unit(random), 1.0f + i * 0.6f, unit(random) }, .friction = 0.8f, .falls = Falls{} });
    }
    float seconds = 0.0f;
    while (w.AnyMoving() && seconds < 60.0f) { Run(w, 0.5f); seconds += 0.5f; }
    std::printf("  a pile of 40 stones: at rest after %.1f s\n", seconds);
    CHECK(seconds < 30.0f);
}

// A ball over the borders between boxes and between pieces of ground: it does not hop
static void TestRolling()
{
    for (const bool ground : { false, true })
    {
        PhysicsWorld w;
        std::vector<PhysicsShapes::Part> pieces;                    // of one body, as a terrain is
        for (int i = 0; i < 12; ++i)
            if (ground) pieces.push_back({ PhysicsShapes::Ground(std::vector<float>(9 * 9, 0.0f), 9, 9, 0.5f, 0.5f, { -2, 0, i * 4.0f - 2 }) });
            else w.Add({ .shape = PhysicsShapes::Box({ 2, 0.5f, 2 }), .position = { 0, -0.5f, i * 4.0f } });
        if (ground) w.Add({ .shape = PhysicsShapes::Together(pieces) });
        const PhysicsWorld::Body ball = w.Add({ .shape = PhysicsShapes::Sphere(0.4f), .position = { 0, 0.4f, 0 }, .falls = Falls{ .mass = 10.0f } });
        w.Push(ball, { 0, 0, 100 });
        float highest = 0.0f, side = 0.0f;
        for (int i = 0; i < 240; ++i)
        {
            Run(w, kFrame);
            const BodyState s = w.StateOf(ball);
            highest = std::max(highest, s.position.y - 0.4f);
            side = std::max(side, std::fabs(s.position.x));
        }
        std::printf("  a ball over %s: %.1f m, at most %.4f m off the ground, %.3f m to the side\n", ground ? "pieces of ground" : "boxes", w.StateOf(ball).position.z, highest, side);
        CHECK(highest < (ground ? 0.01f : 0.05f) && side < 0.1f && w.StateOf(ball).position.z > 15.0f);
    }
}

// A lift with a box on it, and somebody on the box
static void TestLifts()
{
    for (const float fps : { 30.0f, 60.0f, 144.0f })
        for (const XMFLOAT3 way : { XMFLOAT3{ 0, 1.5f, 0 }, XMFLOAT3{ 0, -1.5f, 0 }, XMFLOAT3{ 1.5f, 0, 0 } })
        {
            PhysicsWorld w;
            const PhysicsWorld::Body lift = w.Add({ .shape = PhysicsShapes::Box({ 2, 0.25f, 2 }), .position = { 0, 9.75f, 0 }, .friction = 0.9f });
            const PhysicsWorld::Body box = Crate(w, { 0, 10.5f, 0 }, 0.5f, {}, 0.9f);
            const PhysicsWorld::Character who = w.AddCharacter({}, { 0, 11.0f, 0 });
            for (int i = 0; i < 60; ++i) { Run(w, kFrame); w.MoveCharacter(who, {}, kFrame); }
            float boxOff = 0.0f, whoOff = 0.0f;
            const float dt = 1.0f / fps;
            const int frames = static_cast<int>(fps * 3.0f);
            for (int i = 1; i <= frames; ++i)
            {
                // starts and stops softly, as a Mover does
                const float t = static_cast<float>(i) / frames, f = t * t * (3.0f - 2.0f * t) * 3.0f;
                const XMFLOAT3 now{ way.x * f, 9.75f + way.y * f, way.z * f };
                w.FinishMoves();
                w.MoveTo(lift, now, { 0, 0, 0, 1 });
                w.Step(dt);
                const CharacterState c = w.MoveCharacter(who, {}, dt);
                const BodyState b = w.StateOf(box);
                boxOff = std::max({ boxOff, std::fabs(b.position.x - now.x), std::fabs(b.position.y - now.y - 0.75f) });
                whoOff = std::max({ whoOff, std::fabs(c.feet.x - now.x), std::fabs(c.feet.y - now.y - 1.25f) });
            }
            std::printf("  a lift going (%4.1f, %4.1f) at %3.0f frames a second: the box at most %.3f m off, who stands on it %.3f m\n", way.x, way.y, fps, boxOff, whoOff);
            CHECK(boxOff < 0.06f && whoOff < 0.08f);
            Run(w, 2.0f);
            CHECK(!w.AnyMoving());
        }
}

static void TestACharacterPushes()
{
    // a crate of 37 kg goes along; one of a tonne does not
    for (const float fps : { 30.0f, 60.0f, 144.0f })
    {
        PhysicsWorld w;
        Floor(w);
        const PhysicsWorld::Body light = Crate(w, { 0, 0.25f, 2 }, 0.25f), heavy = Crate(w, { 10, 0.5f, 2 }, 0.5f, { .mass = 1000.0f });
        const PhysicsWorld::Character a = w.AddCharacter({ .stepHeight = 0.2f }, { 0, 0, 0 }), b = w.AddCharacter({}, { 10, 0, 0 });
        CharacterState at, stuck;
        float slowest = 99.0f, before = 0.0f;
        for (int i = 0; i < static_cast<int>(fps * 3.0f); ++i)
        {
            w.FinishMoves();
            w.Step(1.0f / fps);
            at = w.MoveCharacter(a, { .walk = { 0, 0, 2 } }, 1.0f / fps);
            stuck = w.MoveCharacter(b, { .walk = { 0, 0, 2 } }, 1.0f / fps);
            if (i > fps * 1.5f) slowest = std::min(slowest, (at.feet.z - before) * fps);
            before = at.feet.z;
        }
        std::printf("  pushing at %3.0f frames a second: %.2f m walked, never slower than %.2f m/s; the heavy one went %.3f m\n", fps, at.feet.z, slowest, w.StateOf(heavy).position.z - 2.0f);
        CHECK(at.feet.z > 3.0f && w.StateOf(light).position.z > at.feet.z + 0.4f && at.feet.y < 0.05f);
        CHECK(w.StateOf(heavy).position.z < 2.05f && stuck.feet.z < 1.3f);
    }
    // on top of a crate that lies still: both stay
    PhysicsWorld w;
    Floor(w);
    const PhysicsWorld::Body crate = Crate(w, { 0, 0.5f, 0 });
    const PhysicsWorld::Character who = w.AddCharacter({}, { 0.1f, 1.2f, 0 });
    CharacterState s;
    for (int i = 0; i < 240; ++i) { Run(w, kFrame); s = w.MoveCharacter(who, {}, kFrame); }
    CHECK(s.grounded && Near(s.feet.y, 1.0f, 0.02f) && Near(s.feet.x, 0.1f, 0.02f) && Near(w.StateOf(crate).position.y, 0.5f, 0.02f));
    s = w.MoveCharacter(who, { .jumpSpeed = 5.0f }, kFrame);
    CHECK(!s.grounded && s.feet.y > 1.05f);
}

static void TestTheSameEveryTime()
{
    XMFLOAT3 first[2];
    for (int run = 0; run < 2; ++run)
    {
        PhysicsWorld w;
        Floor(w);
        std::vector<PhysicsWorld::BodyDesc> many;
        for (int i = 0; i < 200; ++i)
            many.push_back({ .shape = PhysicsShapes::Box({ 0.3f, 0.3f, 0.3f }), .position = { (i % 5) * 0.55f, 0.5f + (i / 5) * 0.7f, (i % 3) * 0.2f }, .falls = Falls{} });
        const std::vector<PhysicsWorld::Body> bodies = w.AddMany(many);
        Run(w, 3.0f);
        first[run] = w.StateOf(bodies[150]).position;
    }
    CHECK(first[0].x == first[1].x && first[0].y == first[1].y && first[0].z == first[1].z);         // however many workers helped
}

static void TestManyCostLittle()
{
    PhysicsWorld w;
    Floor(w);
    std::vector<PhysicsWorld::BodyDesc> many;
    for (int i = 0; i < 500; ++i)
        many.push_back({ .shape = PhysicsShapes::Box({ 0.4f, 0.4f, 0.4f }), .position = { (i % 10) * 1.0f, 0.5f + (i / 50) * 0.9f, (i / 10 % 5) * 1.0f }, .falls = Falls{} });
    w.AddMany(many);
    const auto time = [&](int frames)
    {
        const auto start = std::chrono::steady_clock::now();
        double worst = 0.0;
        for (int i = 0; i < frames; ++i)
        {
            const auto one = std::chrono::steady_clock::now();
            Run(w, kFrame);
            worst = std::max(worst, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - one).count());
        }
        return std::pair(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / frames, worst);
    };
    const auto moving = time(120);
    Run(w, 20.0f);
    const auto resting = time(120);
    std::printf("  500 boxes in stacks: %.3f ms a frame while they settle (%.3f at most), %.4f ms at rest\n", moving.first, moving.second, resting.first);
    CHECK(!w.AnyMoving());
}

int main()
{
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "falling, at any frame rate, and rest", TestFallAndRest },
        { "masses, locks, thin walls",            TestKinds },
        { "stacks and piles",                     TestStacks },
        { "rolling over borders",                 TestRolling },
        { "lifts carry",                          TestLifts },
        { "a character pushes",                   TestACharacterPushes },
        { "the same every time",                  TestTheSameEveryTime },
        { "many",                                 TestManyCostLittle },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "ok   " : "FAIL ", t.name);
    }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
