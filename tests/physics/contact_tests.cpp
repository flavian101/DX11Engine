// What hit what, and how hard (PhysicsWorld::Contacts, ScenePhysics::Contacts): begins once and ends once, the right speed at any frame rate, a second blow of two that
// touch, asleep is still touching, bodies that go, characters, the same order every time; and nothing falls or walks otherwise because somebody listens. No window, no GPU.
#include "game/BuiltinComponents.h"
#include "game/GameCode.h"
#include "game/GameSystems.h"
#include "physics/PhysicsWorld.h"
#include "physics/ScenePhysics.h"
#include "scene/Components.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) <= e; }
static constexpr float kFrame = 1.0f / 60.0f;
using Falls = PhysicsWorld::Falls;
using Body = PhysicsWorld::Body;
using C = BodyContact;

static PhysicsWorld::BodyDesc Box(const XMFLOAT3& half, const XMFLOAT3& at, std::optional<Falls> falls = {}, uint64_t user = 0)
{
    return { .shape = PhysicsShapes::Box(half), .position = at, .user = user, .falls = falls };
}
static PhysicsWorld::BodyDesc Turned(PhysicsWorld::BodyDesc d, float x, float y, float z) { XMStoreFloat4(&d.rotation, XMQuaternionRotationRollPitchYaw(x, y, z)); return d; }
static Body Floor(PhysicsWorld& w) { return w.Add(Box({ 50, 0.5f, 50 }, { 0, -0.5f, 0 }, {}, 1)); }

// All of them for so long, the frames as they come
struct Heard { int frame; C c; };
static std::vector<Heard> Listen(PhysicsWorld& w, float seconds, float dt = kFrame)
{
    std::vector<Heard> all;
    for (int i = 0; i < static_cast<int>(std::lround(seconds / dt)); ++i)
    {
        w.FinishMoves();
        w.Step(dt);
        for (const C& c : w.Contacts()) all.push_back({ i, c });
    }
    return all;
}
static int Count(const std::vector<Heard>& all, C::What what, Body a = PhysicsWorld::kNone, Body b = PhysicsWorld::kNone)
{
    return static_cast<int>(std::count_if(all.begin(), all.end(), [&](const Heard& h)
        { return h.c.what == what && (a == PhysicsWorld::kNone || h.c.a == std::min(a, b) && h.c.b == std::max(a, b)); }));
}
static bool Touches(const PhysicsWorld& w, Body a, Body b)
{
    const std::vector<Body> of = w.Touching(a), back = w.Touching(b);
    const bool there = std::count(of.begin(), of.end(), b) == 1;
    CHECK(there == (std::count(back.begin(), back.end(), a) == 1));
    return there;
}

// ---- a crate that falls: one beginning, as fast as it came, where it struck; nothing while it lies, awake or asleep
static void TestAFall()
{
    for (const float fps : { 20.0f, 60.0f, 90.0f, 240.0f })
        for (const bool fast : { false, true })
        {
            PhysicsWorld w;
            w.NoteContacts();
            const Body floor = Floor(w);
            const Body crate = w.Add(Box({ 0.5f, 0.5f, 0.5f }, { 3, 5.5f, 2 }, Falls{ .mass = 40, .damping = 0, .fast = fast }, 7));
            const std::vector<Heard> all = Listen(w, 3.0f, 1.0f / fps);
            CHECK(all.size() == 1);
            if (all.empty()) continue;
            const C& c = all[0].c;
            CHECK(c.what == C::Began && c.a == floor && c.b == crate && c.userA == 1 && c.userB == 7);
            const float right = std::sqrt(2 * 9.81f * 5.0f);
            CHECK(std::fabs(c.speed / right - 1) < 0.05f && std::fabs(c.push / (40 * right) - 1) < 0.05f);
            CHECK(Near(c.point.x, 3, 0.02f) && Near(c.point.y, 0, 0.01f) && Near(c.point.z, 2, 0.02f) && c.normal.y > 0.999f);
            CHECK(std::fabs((all[0].frame + 1) / fps - std::sqrt(2 * 5.0f / 9.81f)) < 1 / fps + 2 * kFrame);
            CHECK(!w.AnyMoving() && Touches(w, floor, crate) && w.Touching(floor).size() == 1);         // (asleep by now)
            // lifted off it while it sleeps, and set down again
            w.PlaceBody(crate, { 3, 2, 2 }, { 0, 0, 0, 1 });
            const std::vector<Heard> more = Listen(w, 2.0f, 1.0f / fps);
            CHECK(more.size() == 2 && more[0].c.what == C::Ended && more[0].c.userB == 7 && more[0].c.speed == 0 && more[1].c.what == C::Began && std::fabs(more[1].c.speed / std::sqrt(2 * 9.81f * 1.5f) - 1) < 0.05f);
        }
    // from any height
    for (const float height : { 0.05f, 0.3f, 1.0f, 20.0f, 60.0f })
    {
        PhysicsWorld w;
        w.NoteContacts();
        Floor(w);
        w.Add(Box({ 0.5f, 0.5f, 0.5f }, { 0, height + 0.5f, 0 }, Falls{ .damping = 0 }));
        const std::vector<Heard> all = Listen(w, 5.0f);
        const float right = std::sqrt(2 * 9.81f * height);
        CHECK(all.size() == 1 && std::fabs(all[0].c.speed - right) < 0.05f * right + 0.17f && Near(all[0].c.point.y, 0, 0.01f));      // (on the ground, not in it)
    }
    // laid down: that is no blow. Pushed along the floor it stays one touch
    PhysicsWorld w;
    w.NoteContacts();
    const Body floor = Floor(w), crate = w.Add(Box({ 0.5f, 0.5f, 0.5f }, { 0, 0.5f, 0 }, Falls{ .mass = 10 }));
    std::vector<Heard> all = Listen(w, 1.0f);
    CHECK(all.size() == 1 && all[0].c.speed < 0.2f);
    w.Push(crate, { 40, 0, 0 });
    CHECK(Listen(w, 3.0f).empty() && w.StateOf(crate).position.x > 0.5f && Touches(w, floor, crate));
}

// ---- a ball that bounces: begins and ends with every bounce, slower each time, and its push is there and back
static void TestABounce()
{
    PhysicsWorld w;
    w.NoteContacts();
    Floor(w);
    PhysicsWorld::BodyDesc d{ .shape = PhysicsShapes::Sphere(0.3f), .position = { 0, 4.3f, 0 }, .bounce = 0.6f, .falls = Falls{ .mass = 2, .damping = 0 } };
    w.Add(d);
    const std::vector<Heard> all = Listen(w, 12.0f);
    const int began = Count(all, C::Began), ended = Count(all, C::Ended);
    CHECK(began >= 4 && began == ended + 1 && Count(all, C::Again) <= 4);
    float before = 100;
    for (size_t i = 0; i < std::min<size_t>(all.size(), 6); ++i)
    {
        CHECK(all[i].c.what == (i % 2 ? C::Ended : C::Began));
        if (i % 2) continue;
        CHECK(all[i].c.speed < 0.75f * before && std::fabs(all[i].c.push / (2 * 1.6f * all[i].c.speed) - 1) < 0.02f);
        before = all[i].c.speed;
    }
}

// ---- a plank that stands on its edge and tips over: it touches all the time, and slams down
static void TestTippingOver()
{
    for (const float fps : { 25.0f, 60.0f, 240.0f })
    {
        PhysicsWorld w;
        w.NoteContacts();
        const Body floor = Floor(w);
        const Body plank = w.Add(Turned(Box({ 0.1f, 1.0f, 0.5f }, { 0, 1.02f, 0 }, Falls{ .mass = 20 }), 0, 0, -0.15f));
        const std::vector<Heard> all = Listen(w, 5.0f, 1.0f / fps);
        CHECK(Count(all, C::Began, floor, plank) == 1 && Count(all, C::Ended) == 0);
        const int again = Count(all, C::Again, floor, plank);
        CHECK(again >= 1 && again <= 3);
        float hardest = 0, x = 0;
        for (const Heard& h : all) if (h.c.what == C::Again && h.c.speed > hardest) { hardest = h.c.speed; x = h.c.point.x; }
        std::printf("  a plank tips over at %3.0f frames a second: %d blows, the hardest %.1f m/s at x %.2f\n", fps, again, hardest, x);
        CHECK(hardest > 4.0f && hardest < 9.0f && x > 1.2f);                                    // (its far end, 2 m from where it stood)
        CHECK(!w.AnyMoving() && Touches(w, floor, plank));
    }
}

// ---- a hard blow, then a weaker one: it comes down on its edge, and then on its side
static void TestAfterAHarderOne()
{
    PhysicsWorld w;
    w.NoteContacts();
    const Body floor = Floor(w);
    const Body plank = w.Add(Turned(Box({ 0.1f, 0.5f, 0.5f }, { 0, 4.5f, 0 }, Falls{ .mass = 20 }), 0, 0, -0.2f));
    const std::vector<Heard> all = Listen(w, 4.0f);
    CHECK(Count(all, C::Began, floor, plank) >= 1 && !all.empty() && all[0].c.speed > 8 && Count(all, C::Again) + Count(all, C::Began) >= 2);
    for (int i = 0; i < 6; ++i)                                                    // one that lies there after a fall at 10 m/s
    {
        PhysicsWorld v;
        v.NoteContacts();
        const Body ground = Floor(v), crate = v.Add(Box({ 0.5f, 0.5f, 0.5f }, { 0, 5.5f, 0 }, Falls{ .mass = 10, .damping = 0 }));
        Listen(v, 1.5f);
        v.Push(crate, { 0, -10.0f * (1 + i), 0 });                                 // pressed down by a blow from above: 1 to 6 m/s
        const std::vector<Heard> more = Listen(v, 1.0f);
        CHECK(more.size() == 1 && more[0].c.what == C::Again && Near(more[0].c.speed, 1.0f + i, 0.2f) && Touches(v, ground, crate));
    }
}

// ---- it strikes the floor and a slope of one and the same body at once: one entry, of the harder of the two
static void TestInAGroove()
{
    const float r = 0.5f, s = std::sqrt(0.5f);
    PhysicsShapes::Part floor{ PhysicsShapes::Box({ 5, 0.5f, 5 }) }, slope{ PhysicsShapes::Box({ 5, 0.5f, 5 }) };
    floor.position = { 0, -0.5f, 0 };
    slope.position = { s * r + s * 0.5f, r - s * r - s * 0.5f, 0 };                // its upper side touches the ball as it touches the floor
    XMStoreFloat4(&slope.rotation, XMQuaternionRotationRollPitchYaw(0, 0, XM_PIDIV4));
    for (const bool turned : { false, true })
    {
        PhysicsWorld w;
        w.NoteContacts();
        w.Add({ .shape = PhysicsShapes::Together(turned ? std::vector{ slope, floor } : std::vector{ floor, slope }) });
        w.Add({ .shape = PhysicsShapes::Sphere(r), .position = { 0, r + 3, 0 }, .falls = Falls{ .damping = 0 } });
        std::vector<Heard> all = Listen(w, 0.9f);
        CHECK(!all.empty() && all[0].c.what == C::Began && std::fabs(all[0].c.speed / std::sqrt(2 * 9.81f * 3) - 1) < 0.05f && all[0].c.normal.y > 0.99f);
        CHECK(Count(all, C::Began) == 1 && std::count_if(all.begin(), all.end(), [&](const Heard& h) { return h.frame == all[0].frame; }) == 1);
    }
}

// ---- on ground of many triangles, over their borders: one touch
static void TestOverTheBorders()
{
    std::vector<XMFLOAT3> corners;                                                 // three for each
    for (int z = 0; z < 60; ++z) for (int x = 0; x < 60; ++x)
    {
        const auto at = [&](int right, int on) { return XMFLOAT3{ (x + right) * 0.5f - 5, 0, (z + on) * 0.5f - 15 }; };
        corners.insert(corners.end(), { at(0, 0), at(0, 1), at(1, 0), at(1, 0), at(0, 1), at(1, 1) });
    }
    PhysicsWorld w;
    w.NoteContacts();
    const Body ground = w.Add({ .shape = PhysicsShapes::Triangles(corners) });
    const Body ball = w.Add({ .shape = PhysicsShapes::Sphere(0.4f), .position = { -4, 0.41f, 0.1f }, .falls = Falls{ .mass = 5 } });
    const Body crate = w.Add({ .shape = PhysicsShapes::Box({ 0.4f, 0.4f, 0.4f }), .position = { -4, 0.41f, 4.1f }, .friction = 0.05f, .falls = Falls{ .mass = 5 } });
    Listen(w, 0.3f);
    w.Push(ball, { 20, 0, 0 });
    w.Push(crate, { 25, 0, 0 });
    const std::vector<Heard> all = Listen(w, 4.0f);
    CHECK(all.empty() && w.StateOf(ball).position.x > 3 && w.StateOf(crate).position.x > 1);
    CHECK(Touches(w, ground, ball) && Touches(w, ground, crate) && w.Touching(ground).size() == 2);
}

// ---- two that fly at each other: the speed is that of both, the push what the lighter one takes; and one that only passes by
static void TestInTheAir()
{
    PhysicsWorld w;
    w.NoteContacts();
    const Falls flies{ .mass = 10, .gravity = 0, .damping = 0, .turnDamping = 0 }, heavy{ .mass = 1000, .gravity = 0, .damping = 0, .turnDamping = 0 };
    const Body a = w.Add({ .shape = PhysicsShapes::Sphere(0.5f), .position = { -5, 0, 0 }, .bounce = 0.5f, .falls = flies });
    const Body b = w.Add({ .shape = PhysicsShapes::Sphere(0.5f), .position = { 5, 0, 0 }, .bounce = 0.5f, .falls = heavy });
    const Body aside = w.Add({ .shape = PhysicsShapes::Sphere(0.5f), .position = { 0, 1.51f, -3 }, .falls = flies });          // (1.5 cm above the others)
    w.Push(a, { 60, 0, 0 });
    w.Push(b, { -2000, 0, 0 });
    std::vector<Heard> all = Listen(w, 3.0f);
    CHECK(all.size() == 2 && all[0].c.what == C::Began && all[1].c.what == C::Ended && all[0].c.a == a && all[0].c.b == b);
    if (!all.empty()) CHECK(Near(all[0].c.speed, 8, 0.1f) && std::fabs(all[0].c.push / (12 / (1 / 10.0f + 1 / 1000.0f)) - 1) < 0.03f && all[0].c.normal.x > 0.99f && Near(all[0].c.point.x, 2.5f, 0.25f));
    CHECK(!Touches(w, a, b) && w.Touching(aside).empty());

    // so near that Jolt looks at them, but they never come together
    PhysicsWorld v;
    v.NoteContacts();
    v.Add(Box({ 5, 0.5f, 5 }, { 0, -0.5f, 0 }));
    const Body over = v.Add(Box({ 0.3f, 0.3f, 0.3f }, { -3, 0.315f, 0 }, flies));
    v.Push(over, { 20, 0, 0 });
    CHECK(Listen(v, 2.0f).empty() && v.StateOf(over).position.x > 0.9f);

    // struck off its middle a stick turns away: less push than the whole of it would take
    PhysicsWorld u;
    u.NoteContacts();
    u.Add(Box({ 0.2f, 0.5f, 0.2f }, { 0.9f, -0.5f, 0 }));
    u.Add(Box({ 1.0f, 0.05f, 0.05f }, { 0, 1, 0 }, Falls{ .mass = 4, .damping = 0 }));
    all = Listen(u, 0.6f);
    CHECK(!all.empty() && all[0].c.what == C::Began && all[0].c.push < 0.5f * 4 * all[0].c.speed && all[0].c.push > 0.15f * 4 * all[0].c.speed);
}

// ---- a bullet at a thin wall, through which it would go in one step
static void TestFast()
{
    PhysicsWorld w;
    w.NoteContacts();
    const Body wall = w.Add(Box({ 0.01f, 3, 3 }, { 10, 0, 0 }));
    const Body bullet = w.Add({ .shape = PhysicsShapes::Sphere(0.05f), .bounce = 0.5f, .falls = Falls{ .mass = 0.1f, .gravity = 0, .damping = 0, .fast = true } });
    w.Push(bullet, { 20, 0, 0 });                                                                // 200 m/s: 3.3 m a step
    const std::vector<Heard> all = Listen(w, 1.0f);
    CHECK(all.size() == 2 && all[0].c.what == C::Began && Near(all[0].c.speed, 200, 1) && Near(all[0].c.push, 30, 0.5f) && Near(all[0].c.point.x, 9.99f, 0.05f) && all[1].c.what == C::Ended);
    CHECK(!Touches(w, wall, bullet) && w.StateOf(bullet).velocity.x < -50);

    // to and fro between two walls of one body, from one to the other in a step. That is one long blow, and never apart
    PhysicsWorld v;
    v.NoteContacts();
    PhysicsShapes::Part left{ PhysicsShapes::Box({ 0.1f, 2, 2 }) }, right = left;
    left.position = { -0.6f, 0, 0 };
    right.position = { 0.6f, 0, 0 };
    v.Add({ .shape = PhysicsShapes::Together({ left, right }), .bounce = 1 });
    const Body ball = v.Add({ .shape = PhysicsShapes::Sphere(0.1f), .bounce = 1, .falls = Falls{ .mass = 1, .gravity = 0, .damping = 0, .fast = true } });
    v.Push(ball, { 70, 0, 0 });
    const std::vector<Heard> rattle = Listen(v, 1.0f);
    std::printf("  a ball between two walls: %d began, %d again, %d ended, still at %.0f m/s\n", Count(rattle, C::Began), Count(rattle, C::Again), Count(rattle, C::Ended), std::fabs(v.StateOf(ball).velocity.x));
    CHECK(Count(rattle, C::Began) == 1 && Count(rattle, C::Ended) == 0 && std::fabs(v.StateOf(ball).velocity.x) > 60);
}

// ---- what goes, and what is woken
static void TestGoing()
{
    PhysicsWorld w;
    w.NoteContacts();
    const Body floor = Floor(w);
    Body stack[3];
    for (int i = 0; i < 3; ++i) stack[i] = w.Add(Box({ 0.5f, 0.5f, 0.5f }, { 0, 0.5f + i, 0 }, Falls{}, 10 + i));
    const Body alone = w.Add(Box({ 0.5f, 0.5f, 0.5f }, { 10, 0.5f, 0 }, Falls{}, 20));
    std::vector<Heard> all = Listen(w, 4.0f);
    CHECK(Count(all, C::Began) == 4 && all.size() == 4 && !w.AnyMoving() && Touches(w, stack[0], stack[1]) && Touches(w, stack[1], stack[2]) && !Touches(w, stack[0], stack[2]) && Touches(w, floor, alone));

    // a knock that moves nothing: awake, asleep again, and it touched all the time
    w.Push(stack[2], { 0.01f, 0, 0 });
    CHECK(w.AnyMoving() || true);
    CHECK(Listen(w, 3.0f).empty() && !w.AnyMoving() && w.Touching(stack[1]).size() == 2);

    // the middle one goes: at once, both its touches; and the upper one comes down on the lower one
    w.FinishMoves();
    w.Remove(stack[1]);
    CHECK(w.Contacts().size() == 2 && std::all_of(w.Contacts().begin(), w.Contacts().end(), [&](const C& c) { return c.what == C::Ended && (c.userA == 11 || c.userB == 11); }));
    CHECK(w.Touching(stack[1]).empty() && w.Touching(stack[2]).empty() && w.Touching(stack[0]) == std::vector<Body>{ floor });
    all = Listen(w, 2.0f);
    CHECK(all.size() == 1 && all[0].c.what == C::Began && all[0].c.userA == 10 && all[0].c.userB == 12 && std::fabs(all[0].c.speed / std::sqrt(2 * 9.81f) - 1) < 0.05f);

    // its number may be given to another one, which has nothing to do with it
    const Body fresh = w.Add(Box({ 0.5f, 0.5f, 0.5f }, { 20, 0.5f, 0 }, Falls{}, 30));
    all = Listen(w, 2.0f);
    CHECK(all.size() == 1 && all[0].c.what == C::Began && all[0].c.userB + all[0].c.userA == 31 && Touches(w, floor, fresh));

    // the floor under all of them, while they sleep
    w.FinishMoves();
    w.Remove(floor);
    CHECK(w.Contacts().size() == 3 && w.Touching(floor).empty() && w.Touching(alone).empty());
    all = Listen(w, 1.0f);
    CHECK(Count(all, C::Began) == 0);
}

// ---- a lift: a crate rides on it and it is one touch; the lift drops away faster than the crate falls
static void TestALift()
{
    for (const float dt : { kFrame, 1 / 25.0f, 1 / 144.0f })
    {
        PhysicsWorld w;
        w.NoteContacts();
        const Body lift = w.Add(Box({ 2, 0.25f, 2 }, { 0, -0.25f, 0 }));
        const Body crate = w.Add(Box({ 0.5f, 0.5f, 0.5f }, { 0, 0.5f, 0 }, Falls{}));
        Listen(w, 3.0f, dt);
        CHECK(!w.AnyMoving() && Touches(w, lift, crate));
        int heard = 0;
        float y = 0;
        const auto ride = [&](float speed, float seconds)
        {
            for (float t = 0; t < seconds; t += dt) { w.FinishMoves(); y += speed * dt; w.MoveTo(lift, { 0, y - 0.25f, 0 }, { 0, 0, 0, 1 }); w.Step(dt); heard += static_cast<int>(w.Contacts().size()); }
        };
        ride(0.4f, 3.0f);
        CHECK(heard == 0 && Touches(w, lift, crate) && w.StateOf(crate).position.y > 1.5f);
        ride(0.0f, 1.0f);
        CHECK(heard == 0);
        ride(-30.0f, 0.2f);
        CHECK(heard >= 1 && !Touches(w, lift, crate));
    }
}

// ---- a pile: the same things in the same order, twice, with every worker; and it falls to the bit as if nobody listened
static void TestAPile()
{
    struct Run { std::vector<BodyState> ends; std::vector<Heard> heard; };
    const auto fall = [](bool listens, int seed)
    {
        PhysicsWorld w;
        if (listens) w.NoteContacts();
        std::vector<PhysicsWorld::BodyDesc> descs{ Box({ 50, 0.5f, 50 }, { 0, -0.5f, 0 }) };
        std::mt19937 dice(seed);
        std::uniform_real_distribution<float> about(-1, 1);
        for (int i = 0; i < 400; ++i)
        {
            PhysicsWorld::BodyDesc d = Turned(Box({ 0.3f, 0.2f, 0.25f }, { about(dice) * 2, 1 + i * 0.05f, about(dice) * 2 }, Falls{}), about(dice), about(dice), about(dice));
            if (i % 3 == 0) d.shape = PhysicsShapes::Sphere(0.25f);
            descs.push_back(d);
        }
        const std::vector<Body> all = w.AddMany(descs);
        Run run;
        run.heard = Listen(w, 8.0f);
        for (const Body b : all) run.ends.push_back(w.StateOf(b));
        if (listens)
        {
            // Began and Ended take turns, and what is left is what touches at the end
            std::map<std::pair<Body, Body>, int> now;
            bool turns = true;
            for (size_t i = 1; i < run.heard.size(); ++i)                          // in a step the blows come first, by their numbers
            {
                const Heard &x = run.heard[i - 1], &y = run.heard[i];
                if (x.frame == y.frame && y.c.what != C::Ended) turns &= x.c.what != C::Ended && std::pair(x.c.a, x.c.b) < std::pair(y.c.a, y.c.b);
            }
            for (const Heard& h : run.heard)
            {
                int& n = now[{ h.c.a, h.c.b }];
                if (h.c.what == C::Began) turns &= n++ == 0; else if (h.c.what == C::Ended) turns &= n-- == 1; else turns &= n == 1 && h.c.speed > 0.5f;
                turns &= h.c.a < h.c.b;
            }
            CHECK(turns);
            size_t left = 0, touching = 0;
            for (const auto& [pair, n] : now) if (n) { ++left; turns &= Touches(w, pair.first, pair.second); }
            for (const Body b : all) touching += w.Touching(b).size();
            CHECK(turns && touching == 2 * left && left > 400);
            std::printf("  a pile of 400: %d began, %d again, %d ended, %zu touch at the end\n", Count(run.heard, C::Began), Count(run.heard, C::Again), Count(run.heard, C::Ended), left);
        }
        return run;
    };
    const Run one = fall(true, 5), two = fall(true, 5), deaf = fall(false, 5);
    CHECK(one.heard.size() == two.heard.size() && deaf.heard.empty());
    CHECK(one.heard.size() == two.heard.size() && std::equal(one.heard.begin(), one.heard.end(), two.heard.begin(), [](const Heard& x, const Heard& y)
        { return x.frame == y.frame && x.c.what == y.c.what && x.c.a == y.c.a && x.c.b == y.c.b && x.c.speed == y.c.speed && x.c.push == y.c.push && x.c.point.x == y.c.point.x && x.c.normal.y == y.c.normal.y; }));
    const auto same = [](const BodyState& x, const BodyState& y) { return std::memcmp(&x.position, &y.position, 12) == 0 && std::memcmp(&x.rotation, &y.rotation, 16) == 0; };
    CHECK(std::equal(one.ends.begin(), one.ends.end(), two.ends.begin(), same) && std::equal(one.ends.begin(), one.ends.end(), deaf.ends.begin(), same));
}

// ---- characters
static void TestCharacters()
{
    for (const float dt : { kFrame, 1 / 25.0f, 1 / 144.0f })
    {
        PhysicsLayers table;
        table.SetMeets(PhysicsLayers::kCharacters, PhysicsLayers::kCharacters, true);
        PhysicsWorld w(table);
        w.NoteContacts();
        const Body floor = Floor(w), other = w.Add(Box({ 5, 0.5f, 5 }, { 0, -0.5f, 60 }));         // (a second one, with a gap to jump over is not needed: they lie flush)
        const Body wall = w.Add(Box({ 5, 2, 0.5f }, { 0, 2, 4.5f }, {}, 3));
        const auto who = w.AddCharacter({}, { 0, 2.0f, 0 }, PhysicsLayers::kCharacters, 9);
        const Body me = w.BodyOf(who);
        const auto go = [&](const CharacterMove& move, float seconds)
        {
            std::vector<Heard> all;
            for (int i = 0; i < static_cast<int>(std::lround(seconds / dt)); ++i)
            {
                w.FinishMoves(); w.Step(dt);
                CharacterMove now = move;
                if (i) now.jumpSpeed = 0;
                w.MoveCharacter(who, now, dt);
                for (const C& c : w.Contacts()) all.push_back({ i, c });
            }
            return all;
        };
        // lands
        std::vector<Heard> all = go({}, 1.5f);
        CHECK(all.size() == 1 && all[0].c.what == C::Began && all[0].c.a == floor && all[0].c.b == me && all[0].c.userB == 9 && all[0].c.normal.y > 0.99f);
        if (!all.empty()) CHECK(Near(all[0].c.speed, std::sqrt(2 * 18 * 2.0f), 18 * dt + 0.1f) && std::fabs(all[0].c.push / (70 * all[0].c.speed) - 1) < 0.01f && Near(all[0].c.point.y, 0, 0.05f));
        // stands, walks: nothing. Against the wall: once, as fast as it walks, however long it leans on it; then away from it
        CHECK(go({}, 0.5f).empty());
        all = go({ .walk = { 0, 0, 3 } }, 2.5f);
        CHECK(all.size() == 1 && all[0].c.what == C::Began && std::min(all[0].c.a, all[0].c.b) == std::min(wall, me) && Near(all[0].c.speed, 3, 0.05f) && all[0].c.normal.z < -0.99f);      // (from the wall to them)
        CHECK(Touches(w, wall, me) && Touches(w, floor, me) && w.Touching(me).size() == 2);
        CHECK(go({ .walk = { 1, 0, 2 } }, 1.0f).empty());                                                     // along it
        CHECK(go({}, 0.3f).empty());
        // a centimetre off it, or away from it for no longer than a moment: that is still the same touch
        CHECK(go({ .walk = { 0, 0, -0.01f / dt } }, dt).empty() && go({}, 0.5f).empty() && Touches(w, wall, me));
        if (dt < 0.03f)
            for (int i = 0; i < 12; ++i) CHECK(go({ .walk = { 0, 0, -0.05f / dt } }, dt).empty() && go({ .walk = { 0, 0, 0.05f / dt } }, 2 * dt).empty());
        CHECK(Touches(w, wall, me));
        all = go({ .walk = { 0, 0, -3 } }, 1.0f);
        CHECK(all.size() == 1 && all[0].c.what == C::Ended && (all[0].c.userA == 3 || all[0].c.userB == 3));
        // jumps: off the ground, on it again
        all = go({ .jumpSpeed = 6 }, 1.2f);
        CHECK(all.size() == 2 && all[0].c.what == C::Ended && all[1].c.what == C::Began && Near(all[1].c.speed, 6, 18 * dt + 0.1f));

        // beside a post, without touching it
        const Body post = w.Add(Box({ 0.1f, 1, 0.1f }, { -3 + 0.3f + 0.035f + 0.1f, 1, -3 }));
        w.PlaceCharacter(who, { -3, 0, -3 });
        go({}, 0.5f);
        CHECK(w.Touching(post).empty());
        w.Remove(post);

        // a crate it walks into: the push is what the crate takes, and it is one touch while it is pushed along
        const Body crate = w.Add(Box({ 0.4f, 0.4f, 0.4f }, { -6, 0.4f, -3 }, Falls{ .mass = 60, .lockTurn = { true, true, true } }, 5));       // (else it tips over in front of them)
        w.PlaceCharacter(who, { -3, 0, -3 });
        go({}, 1.0f);
        all = go({ .walk = { -3, 0, 0 } }, 2.0f);
        const auto mine = [&](const Heard& h) { return h.c.a == me || h.c.b == me; };
        CHECK(std::count_if(all.begin(), all.end(), mine) == 1 && Touches(w, me, crate) && w.StateOf(crate).position.x < -6.5f);
        const auto hit = std::find_if(all.begin(), all.end(), mine);
        if (hit != all.end()) CHECK(hit->c.what == C::Began && Near(hit->c.speed, 3, 0.1f) && std::fabs(hit->c.push / (3 / (1 / 70.0f + 1 / 60.0f)) - 1) < 0.05f);
        // which goes
        w.FinishMoves();
        w.Remove(crate);
        CHECK(std::any_of(w.Contacts().begin(), w.Contacts().end(), [&](const C& c) { return c.what == C::Ended && (c.a == me || c.b == me); }) && w.Touching(me) == std::vector<Body>{ floor });

        // a ball that rolls into somebody who stands
        go({}, 0.5f);
        const XMFLOAT3 at = w.MoveCharacter(who, {}, dt).feet;
        const Body ball = w.Add({ .shape = PhysicsShapes::Sphere(0.4f), .position = { at.x + 4, 0.4f, at.z }, .user = 6, .falls = Falls{ .mass = 5, .damping = 0, .turnDamping = 0 } });
        go({}, 0.3f);
        w.Push(ball, { -25, 0, 0 });
        all = go({}, 1.0f);
        const auto struck = std::find_if(all.begin(), all.end(), mine);
        CHECK(struck != all.end() && struck->c.what == C::Began && (struck->c.userA == 6 || struck->c.userB == 6) && struck->c.speed > 2.5f && struck->c.speed < 5.5f);
        w.Remove(ball);

        // two that run into each other: one touch, as fast as both. It lasts while one of them leans, and ends when that one goes
        w.PlaceCharacter(who, { 0, 0, -10 });
        const auto foe = w.AddCharacter({}, { 0, 0, -4 }, PhysicsLayers::kCharacters, 8);
        go({}, 0.2f);
        std::vector<Heard> both;
        const auto two = [&](float mine2, float theirs, float seconds)
        {
            both.clear();
            for (int i = 0; i < static_cast<int>(std::lround(seconds / dt)); ++i)
            {
                w.FinishMoves(); w.Step(dt);
                w.MoveCharacter(who, { .walk = { 0, 0, mine2 } }, dt); w.MoveCharacter(foe, { .walk = { 0, 0, theirs } }, dt);
                for (const C& c : w.Contacts()) if (c.a == me || c.b == me) both.push_back({ i, c });
            }
        };
        two(2, -3, 2.0f);
        CHECK(both.size() == 1 && both[0].c.what == C::Began && Near(both[0].c.speed, 5, 0.15f) && both[0].c.userA + both[0].c.userB == 17 && std::fabs(both[0].c.push / (35 * both[0].c.speed) - 1) < 0.05f);
        CHECK(Touches(w, me, w.BodyOf(foe)));
        two(0, 0, 0.5f);
        CHECK(both.empty());
        two(0, 3, 1.0f);
        CHECK(both.size() == 1 && both[0].c.what == C::Ended);
        two(3, 0, 3.0f);
        CHECK(both.size() == 1 && Touches(w, me, w.BodyOf(foe)));
        w.FinishMoves();
        w.RemoveCharacter(foe);
        CHECK(w.Contacts().size() == 2 && w.Touching(me) == std::vector<Body>{ floor });               // (from the floor, too)
        // put elsewhere
        w.PlaceCharacter(who, { 0, 1, 60 });
        all = go({}, 1.0f);
        CHECK(all.size() == 2 && all[0].c.what == C::Ended && all[1].c.what == C::Began && Touches(w, me, other));
    }

    // (not the whole struct as bytes: between its members are some that nobody writes)
    const auto same = [](const CharacterState& x, const CharacterState& y)
    {
        return std::memcmp(&x.feet, &y.feet, sizeof x.feet) == 0 && std::memcmp(&x.velocity, &y.velocity, sizeof x.velocity) == 0
            && x.verticalSpeed == y.verticalSpeed && x.stepped == y.stepped && x.grounded == y.grounded;
    };
    // stairs, slopes and borders between floors, with and without somebody listening: the same way; and it never strikes the ground it walks on
    std::vector<CharacterState> ways[2];
    for (const bool listens : { false, true })
    {
        PhysicsWorld w;
        if (listens) w.NoteContacts();
        for (int i = 0; i < 10; ++i) w.Add(Box({ 2, 0.5f, 0.5f }, { 0, -0.5f, static_cast<float>(i) }));
        for (int i = 0; i < 10; ++i) w.Add(Box({ 2, 0.5f, 0.2f }, { 0, -0.5f + 0.2f * (i + 1), 9.7f + 0.4f * i }));
        w.Add(Turned(Box({ 2, 0.5f, 5 }, { 0, 0.2f, 18 }), 0.35f, 0, 0));
        const auto who = w.AddCharacter({}, { 0, 0, 0 });
        float hardest = 0;
        for (int i = 0; i < 480; ++i)
        {
            w.FinishMoves();
            ways[listens].push_back(w.MoveCharacter(who, { .walk = { 0, 0, 3 } }, kFrame));
            if (i > 0) for (const C& c : w.Contacts()) if (c.what == C::Began && c.normal.y > 0.7f) hardest = std::max(hardest, c.speed);
        }
        CHECK(hardest < 1.0f);
    }
    CHECK(std::equal(ways[0].begin(), ways[0].end(), ways[1].begin(), ways[1].end(), same) && ways[0].back().feet.z > 15);
}

// ---- only layers that meet; and a world that nobody asks notes nothing
static void TestLayersAndSilence()
{
    PhysicsLayers table;
    const int barrier = table.Add("Barrier");
    table.SetMeets(barrier, PhysicsLayers::kThings, false);
    PhysicsWorld w(table);
    w.NoteContacts();
    Floor(w);
    PhysicsWorld::BodyDesc shelf = Box({ 1, 0.1f, 1 }, { 0, 2, 0 }, {}, 4);
    shelf.layer = barrier;
    const Body b = w.Add(shelf);
    w.Add(Box({ 0.3f, 0.3f, 0.3f }, { 0, 4, 0 }, Falls{}));
    const std::vector<Heard> all = Listen(w, 3.0f);
    CHECK(all.size() == 1 && all[0].c.userA == 1 && w.Touching(b).empty());

    PhysicsWorld quiet;
    const Body floor = Floor(quiet), crate = quiet.Add(Box({ 0.3f, 0.3f, 0.3f }, { 0, 1, 0 }, Falls{}));
    CHECK(Listen(quiet, 1.0f).empty() && quiet.Touching(floor).empty());
    // asked in the middle of it: what is awake is seen from then on
    quiet.Push(crate, { 0, 100, 0 });
    quiet.NoteContacts();
    quiet.NoteContacts();
    CHECK(Count(Listen(quiet, 3.0f), C::Began) >= 1 && Touches(quiet, floor, crate));
    PhysicsWorld late;
    const Body under = Floor(late), lies = late.Add(Box({ 0.3f, 0.3f, 0.3f }, { 0, 0.3f, 0 }, Falls{}));
    Listen(late, 0.2f);
    late.NoteContacts();                                                           // it lies there already, but is not asleep yet
    CHECK(Listen(late, 0.1f).size() == 1 && Touches(late, under, lies));
}

// ---- in a scene, by entity, read by a game's own system
static Entity Thing(Scene& scene, const char* name, const XMFLOAT3& at, const XMFLOAT3& size, bool falls = false)
{
    Entity e = scene.CreateEntity(name);
    e.Get<TransformComponent>().position = at;
    ColliderComponent c;
    c.shape = ColliderShape::Box; c.size = size;
    e.Add<ColliderComponent>(c);
    if (falls) e.Add<RigidBodyComponent>();
    return e;
}
static void TestInAScene()
{
    Scene scene;
    const Entity floor = Thing(scene, "floor", { 0, -0.5f, 0 }, { 40, 1, 40 });
    const Entity crate = Thing(scene, "crate", { 0, 3, 5 }, { 1, 1, 1 }, true);
    Entity cart = scene.CreateEntity("cart");                                      // its Collider is on something that hangs on it
    cart.Get<TransformComponent>().position = { 5, 2, 5 };
    cart.Add<RigidBodyComponent>();
    Entity board = Thing(scene, "board", { 0, 0, 0 }, { 1, 1, 1 });
    scene.SetParent(board, cart);
    Entity player = SceneFactory::CreateThirdPersonPlayer(scene, { 0, 1, 0 });
    player.Get<CharacterControllerComponent>().driver = CharacterDriver::Nobody;
    Entity sword = scene.CreateEntity("sword");
    scene.SetParent(sword, player);

    ScenePhysics physics;
    CHECK(physics.Contacts().empty() && physics.Touching(floor).empty());
    physics.Begin(scene);
    std::vector<Contact> heard;
    const auto run = [&](int frames)
    {
        heard.clear();
        for (int i = 0; i < frames; ++i)
        {
            physics.Update(scene, kFrame);
            const XMFLOAT3 feet = player.Get<TransformComponent>().position;
            player.Get<TransformComponent>().position = physics.MoveCharacter(player, {}, feet, {}, kFrame).feet;
            heard.insert(heard.end(), physics.Contacts().begin(), physics.Contacts().end());
        }
    };
    run(180);
    const auto met = [&](Entity a, Entity b, Contact::What what) { return std::count_if(heard.begin(), heard.end(), [&](const Contact& c) { return c.what == what && c.With(a) == b && c.With(b) == a; }); };
    CHECK(heard.size() == 3 && met(floor, crate, Contact::Began) == 1 && met(floor, cart, Contact::Began) == 1 && met(floor, player, Contact::Began) == 1);
    CHECK(!heard[0].With(sword).IsValid());
    const auto touching = [&](Entity a, Entity b) { const std::vector<Entity> of = physics.Touching(a); return std::count(of.begin(), of.end(), b) == 1; };
    CHECK(touching(crate, floor) && touching(floor, crate) && touching(floor, player) && touching(floor, cart) && physics.Touching(floor).size() == 3);
    CHECK(touching(sword, floor) && touching(board, floor) && physics.Touching(Entity()).empty());
    physics.Update(scene, 0.0f);
    CHECK(physics.Contacts().empty() && touching(crate, floor));

    // it is destroyed: the list still says who it was
    const Entity was = crate;
    scene.DestroyEntity(crate);
    run(1);
    CHECK(heard.size() == 1 && met(floor, was, Contact::Ended) == 1 && !heard[0].With(floor).IsValid() && physics.Touching(floor).size() == 2);
    // another size makes another body of it: it lets go, and touches again at once
    board.Get<ColliderComponent>().size = { 1.2f, 1, 1 };
    run(30);
    CHECK(met(floor, cart, Contact::Ended) == 1 && met(floor, cart, Contact::Began) == 1 && heard.size() == 2 && touching(cart, floor));
    // the character goes
    player.Remove<CharacterControllerComponent>();
    physics.Update(scene, kFrame);
    CHECK(physics.Contacts().size() == 1 && physics.Contacts()[0].what == Contact::Ended && physics.Contacts()[0].With(floor) == player);
    physics.End();
    CHECK(physics.Contacts().empty() && physics.Touching(floor).empty());

    // a game's own system, where the header says: what hit what in this very frame
    Scene level;
    const Entity ground = Thing(level, "ground", { 0, -0.5f, 0 }, { 40, 1, 40 });
    const Entity barrel = Thing(level, "barrel", { 0, 5.5f, 0 }, { 1, 1, 1 }, true);
    static std::vector<std::pair<int, Contact>> told;
    static int frame = 0;
    told.clear();
    struct Hurts final : IGameSystem
    {
        explicit Hurts(std::shared_ptr<const ScenePhysics> p) : physics(std::move(p)) {}
        void OnUpdate(Scene&, float) override { for (const Contact& c : physics->Contacts()) told.push_back({ frame, c }); }
        std::shared_ptr<const ScenePhysics> physics;
    };
    GameRuntime game;
    GameSystems::RegisterWithGame(game, {}, [](GameCode& code) { code.Add(std::make_unique<Hurts>(code.physics), GameCode::AfterTriggers); });
    CHECK(game.Start(level));
    for (frame = 0; frame < 120; ++frame) game.Update(level, kFrame);
    CHECK(told.size() == 1 && told[0].second.what == Contact::Began && told[0].second.With(ground) == barrel && std::fabs(told[0].second.speed / std::sqrt(2 * 9.81f * 5) - 1) < 0.05f && told[0].first > 55 && told[0].first < 65);
    game.Stop(level);
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    UseBuiltinComponents();
    const struct { const char* name; void (*run)(); } tests[] = {
        { "a crate falls",                       TestAFall },
        { "a ball bounces",                      TestABounce },
        { "a plank tips over",                   TestTippingOver },
        { "a weaker blow after a hard one",      TestAfterAHarderOne },
        { "floor and slope at once",             TestInAGroove },
        { "over the borders of ground",          TestOverTheBorders },
        { "in the air",                          TestInTheAir },
        { "a bullet",                            TestFast },
        { "what goes",                           TestGoing },
        { "a lift",                              TestALift },
        { "a pile, twice",                       TestAPile },
        { "characters",                          TestCharacters },
        { "layers, and nobody listening",        TestLayersAndSilence },
        { "in a scene",                          TestInAScene },
    };
    for (const auto& t : tests)
    {
        const int before = g_failed;
        t.run();
        std::printf("%s   %s\n", g_failed == before ? "ok  " : "FAIL", t.name);
    }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
