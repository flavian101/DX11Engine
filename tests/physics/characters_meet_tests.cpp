// Characters among themselves: rays and sweeps find them when they are asked for (and only then), and two whose layers meet stop each other. What a character does
// alone, and what falls round it, is what it was. No GPU, no window.
#include "game/BuiltinComponents.h"
#include "physics/PhysicsWorld.h"
#include "physics/ScenePhysics.h"
#include "scene/Components.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <vector>

using namespace DXEngine;
using namespace DirectX;
using L = PhysicsLayers;

static int g_failed = 0;
#define CHECK(x) do { if (!(x)) { std::printf("  FAILED line %d: %s\n", __LINE__, #x); ++g_failed; } } while (0)
static bool Near(float a, float b, float within = 0.03f) { return std::fabs(a - b) <= within; }
static constexpr float kFrame = 1.0f / 60.0f;
static constexpr float kWide = 0.6f;                                     // two of the usual ones touch when their middles are so far apart

static L Meeting(bool meet = true) { L t; t.SetMeets(L::kCharacters, L::kCharacters, meet); return t; }
static PhysicsWorld::BodyDesc Box(const XMFLOAT3& half, const XMFLOAT3& at, uint64_t user = 0) { return { .shape = PhysicsShapes::Box(half), .position = at, .user = user }; }
static void Floor(PhysicsWorld& w) { w.Add(Box({ 50, 0.5f, 50 }, { 0, -0.5f, 0 }, 99)); }
static float Apart(const XMFLOAT3& a, const XMFLOAT3& b) { return std::hypot(a.x - b.x, a.z - b.z); }

static void TestTheMask()
{
    L t;
    const int foes = t.Add("Foes");
    CHECK(LayerMask().Has(0) && LayerMask().Has(L::kMost - 1) && !LayerMask().HasCharacters(L::kCharacters) && !LayerMask().HasCharacters(foes));
    const LayerMask m = t.Mask({ "foes", "world" });
    CHECK(m.Has(foes) && m.HasCharacters(foes) && m.Has(0) && m.HasCharacters(0) && !m.Has(L::kCharacters) && !m.HasCharacters(L::kCharacters));
    CHECK(t.Mask(std::vector<std::string>{ "foes", "world" }) == m && (t.Mask({ "foes" }) | t.Mask({ "world" })) == m);
    CHECK(m.WithoutCharacters().Has(foes) && !m.WithoutCharacters().HasCharacters(foes) && !m.OnlyCharacters().Has(foes) && m.OnlyCharacters().HasCharacters(foes));
    CHECK(t.MetBy(L::kCharacters).HasCharacters(foes) && !t.MetBy(L::kCharacters).HasCharacters(L::kCharacters) && !t.MetBy(L::kCamera).HasCharacters(L::kCharacters));
}

static void TestTheyAreFound()
{
    L t;
    const int foes = t.Add("Foes", L::kCharacters), last = [&] { while (t.Count() < L::kMost) t.Add("More"); return t.Count() - 1; }();
    PhysicsWorld w(t);
    Floor(w);
    const size_t bodies = w.BodyCount();
    const auto who = w.AddCharacter({}, { 5, 0, 0 }, L::kCharacters, 1), foe = w.AddCharacter({ .radius = 0.5f, .height = 2.5f }, { 10, 0, 0 }, foes, 2), far = w.AddCharacter({}, { 15, 0, 0 }, last, 3);
    CHECK(w.BodyCount() == bodies);
    PhysicsHit h;
    const auto ray = [&](LayerMask what, PhysicsWorld::Body except = PhysicsWorld::kNone) -> uint64_t { return w.Raycast({ 0, 1, 0 }, { 1, 0, 0 }, 100, h, what, except) ? h.user : 0; };
    const auto sweep = [&](LayerMask what, PhysicsWorld::Body except = PhysicsWorld::kNone, float radius = 0.2f) -> uint64_t { return w.SweepSphere({ 0, 1, 0 }, radius, { 1, 0, 0 }, 100, h, what, except) ? h.user : 0; };
    const LayerMask everybody = t.Mask({ "characters", "foes" }) | t.MetBy(L::kWorld);
    CHECK(ray({}) == 0 && sweep({}) == 0 && ray(t.Mask({ "world", "things" })) == 0);
    CHECK(ray(t.Mask({ "characters" })) == 1 && Near(h.distance, 4.7f, 1e-3f) && Near(h.normal.x, -1.0f, 1e-3f));
    CHECK(sweep(t.Mask({ "characters" })) == 1 && Near(h.distance, 4.5f, 1e-2f) && Near(h.point.x, 4.7f, 1e-2f));
    CHECK(ray(t.Mask({ "foes" })) == 2 && Near(h.distance, 9.5f, 1e-3f) && sweep(t.Mask({ "foes" })) == 2);
    CHECK(ray(t.MetBy(L::kCharacters)) == 3 && ray(everybody) == 1 && sweep(everybody) == 1);
    CHECK(ray(everybody.WithoutCharacters()) == 0 && sweep(everybody.WithoutCharacters()) == 0);
    // as tall as it is, and no taller
    CHECK(w.Raycast({ 5, 9, 0 }, { 0, -1, 0 }, 100, h, everybody) && h.user == 1 && Near(h.point.y, 1.8f, 1e-3f) && w.Raycast({ 10, 9, 0 }, { 0, -1, 0 }, 100, h, everybody) && Near(h.point.y, 2.5f, 1e-3f));
    // through one of them, for who strikes from inside themselves
    CHECK(ray(everybody, w.BodyOf(who)) == 2 && sweep(everybody, w.BodyOf(who)) == 2 && sweep(everybody, w.BodyOf(who), 0.0f) == 2);
    CHECK(w.Raycast({ 5, 1, 0 }, { 1, 0, 0 }, 100, h, everybody) && h.user == 1 && h.distance == 0.0f && w.Raycast({ 5, 1, 0 }, { 1, 0, 0 }, 100, h, everybody, w.BodyOf(who)) && h.user == 2);
    // a wall before them, and what only looks for them
    const auto wall = w.Add(Box({ 0.5f, 5, 5 }, { 2, 0, 0 }, 7));
    CHECK(ray({}) == 7 && ray(everybody) == 7 && sweep(everybody) == 7 && ray(t.Mask({ "world", "characters" })) == 7 && ray(everybody.OnlyCharacters()) == 1);
    CHECK(ray(everybody, wall) == 1 && sweep(everybody, wall) == 1);
    w.Remove(wall);

    // they are found where they are: once they walked, were put elsewhere, rode a lift
    CharacterState s;
    for (int i = 0; i < 60; ++i) s = w.MoveCharacter(who, { .walk = { 0, 0, 2 } }, kFrame);
    CHECK(ray(t.Mask({ "characters" })) == 0 && w.Raycast({ 0, 1, s.feet.z }, { 1, 0, 0 }, 100, h, everybody) && h.user == 1 && Near(h.distance, 4.7f, 1e-3f));
    w.PlaceCharacter(who, { 3, 0, 0 });
    CHECK(ray(everybody) == 1 && Near(h.distance, 2.7f, 1e-3f) && !w.Raycast({ 0, 1, s.feet.z }, { 1, 0, 0 }, 100, h, everybody));
    w.PlaceCharacter(who, { 30, 1, 30 });
    const auto lift = w.Add(Box({ 2, 0.5f, 2 }, { 30, 0.5f, 30 }));
    for (int i = 0; i < 60; ++i)
    {
        w.MoveTo(lift, { 30, 0.5f + 0.05f * i, 30 }, { 0, 0, 0, 1 });
        s = w.MoveCharacter(who, {}, kFrame);
        w.FinishMoves();
        CHECK(w.Raycast({ 30, 20, 30 }, { 0, -1, 0 }, 100, h, everybody) && h.user == 1 && Near(h.point.y, s.feet.y + 1.8f, 1e-3f));
    }
    CHECK(s.feet.y > 3.5f);

    // gone
    w.RemoveCharacter(foe);
    CHECK(ray(everybody) == 3 && w.BodyOf(foe) == PhysicsWorld::kNone && w.BodyCount() == bodies + 1);
    w.RemoveCharacter(foe);
    for (int n = 0; n < 300; ++n) w.RemoveCharacter(w.AddCharacter({}, { 1, 0, 0 }, L::kCharacters, 5));
    CHECK(ray(everybody) == 3 && w.BodyCount() == bodies + 1);
    w.RemoveCharacter(far);
    CHECK(ray(everybody) == 0);
}

// What falls does not notice them
static void TestWhatFallsPassesThem()
{
    std::vector<BodyState> ways[2];
    for (const bool there : { false, true })
    {
        PhysicsWorld w(Meeting());
        Floor(w);
        std::vector<PhysicsWorld::Body> boxes;
        for (int i = 0; i < 12; ++i)
        {
            PhysicsWorld::BodyDesc d = Box({ 0.2f, 0.2f, 0.2f }, { 0.05f * i, 2.0f + i, 0.03f * i });
            d.falls = PhysicsWorld::Falls{};
            boxes.push_back(w.Add(d));
        }
        if (there) for (int i = 0; i < 5; ++i) w.AddCharacter({}, { 0.3f * i - 0.6f, 0, 0 });
        for (int i = 0; i < 240; ++i)
        {
            w.FinishMoves();
            w.Step(kFrame);
            for (const auto b : boxes) ways[there].push_back(w.StateOf(b));
        }
        CHECK(!w.Overlaps(boxes[0]));
        if (there) { w.PlaceBody(boxes[0], { 0, 1, 0 }, { 0, 0, 0, 1 }); CHECK(!w.Overlaps(boxes[0]) && !w.Overlaps(boxes[0], true)); }
    }
    // (not the whole struct as bytes: behind its last member are some that nobody writes)
    const auto same = [](const BodyState& x, const BodyState& y) { return std::memcmp(&x, &y, offsetof(BodyState, resting)) == 0 && x.resting == y.resting; };
    CHECK(std::equal(ways[0].begin(), ways[0].end(), ways[1].begin(), ways[1].end(), same));
}

// Alone it goes to a hair as it went when characters did not meet: its own capsule is in the way of none of its searches
static void TestItIsNotInItsOwnWay()
{
    for (const float dt : { kFrame, 1.0f / 25.0f, 1.0f / 200.0f })
    for (const float slope : { 50.0f, 25.0f })                           // (with the flatter one its foot is over the edges it stands on)
    {
        std::vector<CharacterState> ways[2];
        for (const bool meet : { false, true })
        {
            PhysicsWorld w(Meeting(meet));
            Floor(w);
            for (int i = 0; i < 8; ++i) w.Add(Box({ 5, 0.125f * (i + 1), 5 }, { 0, 0.125f * (i + 1), 2.0f + 0.3f * i + 5 }));      // steps
            PhysicsWorld::BodyDesc ramp = Box({ 3, 0.5f, 10 }, { 12, 0, 6 });
            XMStoreFloat4(&ramp.rotation, XMQuaternionRotationRollPitchYaw(-0.35f, 0, 0));
            w.Add(ramp);
            w.Add(Box({ 1, 0.5f, 5 }, { -8, 2.2f, 5 }));                                                                                   // a low ceiling
            for (const float x : { 0.0f, 0.25f, 12.0f, -8.0f, 5.1f })
            {
                const auto who = w.AddCharacter({ .maxSlope = slope }, { x, 0.1f, -1 });
                for (float time = 0; time < 4.0f; time += dt) ways[meet].push_back(w.MoveCharacter(who, { .walk = { 0.2f, 0, 2.5f }, .jumpSpeed = time > 2.5f && time < 2.6f ? 5.0f : 0.0f }, dt));
                w.RemoveCharacter(who);
            }
            for (const float speed : { 0.4f, 1.5f, 4.0f })               // and down the steps
            {
                const auto who = w.AddCharacter({ .maxSlope = slope }, { 0, 2, 5 });
                for (float time = 0; time < 5.0f / speed && time < 5.0f; time += dt) ways[meet].push_back(w.MoveCharacter(who, { .walk = { 0.1f, 0, -speed } }, dt));
                w.RemoveCharacter(who);
            }
            // (and over nothing at all)
            const auto who = w.AddCharacter({}, { 100, 0, 100 });
            for (float time = 0; time < 2.0f; time += dt) ways[meet].push_back(w.MoveCharacter(who, { .walk = { 1, 0, 0 }, .jumpSpeed = time < 0.1f ? 5.0f : 0.0f }, dt));
        }
        CHECK(ways[0].size() == ways[1].size());
        float most = 0.0f;
        for (size_t i = 0; i < ways[0].size(); ++i)
            most = std::max({ most, Apart(ways[0][i].feet, ways[1][i].feet), std::fabs(ways[0][i].feet.y - ways[1][i].feet.y), ways[0][i].grounded != ways[1][i].grounded ? 1.0f : 0.0f });
        CHECK(most == 0.0f);
    }
}

static void TestOneStopsAnother()
{
    for (const bool meet : { true, false })
        for (const float dt : { kFrame, 0.05f, 1.0f / 240.0f })
        {
            const L t = Meeting(meet);
            // one walks at one that stands: it stops before it and moves it by nothing
            PhysicsWorld w(t);
            Floor(w);
            const auto a = w.AddCharacter({}, { 0, 0, 0 }), b = w.AddCharacter({}, { 0, 0, 3 });
            CharacterState as, bs;
            float nearest = 99.0f;
            for (float time = 0; time < 3.0f; time += dt)
            {
                as = w.MoveCharacter(a, { .walk = { 0, 0, 3 } }, dt);
                bs = w.MoveCharacter(b, {}, dt);
                nearest = std::min(nearest, Apart(as.feet, bs.feet));
                CHECK(as.grounded && bs.grounded && Near(as.feet.y, 0.0f) && Near(bs.feet.y, 0.0f));
            }
            CHECK(Near(bs.feet.z, 3.0f, 1e-3f) && Near(bs.feet.x, 0.0f, 1e-3f));
            if (meet) CHECK(nearest > kWide - 0.01f && as.feet.z < 2.42f && as.feet.z > 2.3f && std::fabs(as.velocity.z) < 0.05f);
            else CHECK(as.feet.z > 8.5f);

            // both walk, each at the other
            PhysicsWorld v(t);
            Floor(v);
            const auto c = v.AddCharacter({}, { 0, 0, 0 }), d = v.AddCharacter({}, { 0, 0, 4 });
            nearest = 99.0f;
            for (float time = 0; time < 3.0f; time += dt)
            {
                as = v.MoveCharacter(c, { .walk = { 0, 0, 3 } }, dt);
                bs = v.MoveCharacter(d, { .walk = { 0, 0, -3 } }, dt);
                nearest = std::min(nearest, Apart(as.feet, bs.feet));
            }
            if (meet) CHECK(nearest > kWide - 0.02f && as.feet.z < bs.feet.z && Near(as.feet.y, 0.0f) && Near(bs.feet.y, 0.0f));
            else CHECK(as.feet.z > 8.0f && bs.feet.z < -4.0f);

            // not straight at it: past it along its side
            PhysicsWorld u(t);
            Floor(u);
            const auto e = u.AddCharacter({}, { 0.25f, 0, 0 }), f = u.AddCharacter({}, { 0, 0, 3 });
            nearest = 99.0f;
            for (float time = 0; time < 5.0f; time += dt)
            {
                as = u.MoveCharacter(e, { .walk = { 0, 0, 3 } }, dt);
                bs = u.MoveCharacter(f, {}, dt);
                nearest = std::min(nearest, Apart(as.feet, bs.feet));
            }
            CHECK(as.feet.z > 5.0f && (meet ? nearest > kWide - 0.01f && as.feet.x > 0.55f : Near(as.feet.x, 0.25f)));
        }

    // which of them meet is said by their layers
    L t;
    const int foes = t.Add("Foes", L::kCharacters);
    t.SetMeets(L::kCharacters, foes, true);
    PhysicsWorld w(t);
    Floor(w);
    const auto a = w.AddCharacter({}, { 0, 0, 0 }), friendly = w.AddCharacter({}, { 0, 0, 2 }), foe = w.AddCharacter({}, { 0, 0, 5 }, foes), other = w.AddCharacter({}, { 0, 0, 9 }, foes);
    CharacterState s, o;
    for (int i = 0; i < 180; ++i) { s = w.MoveCharacter(a, { .walk = { 0, 0, 3 } }, kFrame); o = w.MoveCharacter(other, { .walk = { 0, 0, -1 } }, kFrame); }
    CHECK(s.feet.z > 4.3f && s.feet.z < 4.42f && o.feet.z < 6.1f);
    for (int i = 0; i < 180; ++i) o = w.MoveCharacter(other, { .walk = { 0, 0, -1 } }, kFrame);
    CHECK(o.feet.z > 4.9f && o.feet.z < 5.1f);                           // (through the foe, up to the one that is none)
    w.RemoveCharacter(foe);
    w.RemoveCharacter(other);
    for (int i = 0; i < 60; ++i) s = w.MoveCharacter(a, { .walk = { 0, 0, 3 } }, kFrame);
    CHECK(s.feet.z > 7.0f);
    (void)friendly;
}

static void TestACrowd()
{
    for (const float dt : { kFrame, 0.05f })
    {
        PhysicsWorld w(Meeting());
        Floor(w);
        w.Add(Box({ 0.5f, 2, 0.5f }, { 0, 2, 0 }));                      // a post they all want to be at
        constexpr int kMany = 24;
        std::vector<PhysicsWorld::Character> all;
        std::vector<CharacterState> now(kMany);
        for (int i = 0; i < kMany; ++i)
        {
            const float turn = 2.0f * std::numbers::pi_v<float> * i / kMany, away = 5.0f + (i % 3);
            now[static_cast<size_t>(i)].feet = { std::cos(turn) * away, 0, std::sin(turn) * away };
            all.push_back(w.AddCharacter({}, now[static_cast<size_t>(i)].feet));
        }
        float nearest = 99.0f, highest = 0.0f, lowest = 0.0f;
        std::vector<XMFLOAT3> before;
        float crept = 0.0f;
        for (float time = 0; time < 12.0f; time += dt)
        {
            for (size_t i = 0; i < all.size(); ++i)
            {
                const XMFLOAT3 at = now[i].feet;
                const float away = std::hypot(at.x, at.z);
                now[i] = w.MoveCharacter(all[i], { .walk = { -at.x / away * 2.0f, 0, -at.z / away * 2.0f } }, dt);
                highest = std::max(highest, now[i].feet.y);
                lowest = std::min(lowest, now[i].feet.y);
            }
            for (size_t i = 0; i < all.size(); ++i) for (size_t k = 0; k < i; ++k) nearest = std::min(nearest, Apart(now[i].feet, now[k].feet));
        }
        for (const CharacterState& s : now) { crept = std::max(crept, std::hypot(s.feet.x, s.feet.z)); CHECK(s.grounded); }
        CHECK(nearest > kWide - 0.03f && highest < 0.05f && lowest > -0.02f && crept < 4.0f);
        if (g_failed) std::printf("  a crowd at %.3f s: nearest %.3f, height %.3f to %.3f, farthest from the post %.2f\n", dt, nearest, lowest, highest, crept);
    }
}

// Put into each other (a game that places somebody there), on each other's head, on a lift, against a wall
static void TestOddPlaces()
{
    for (const XMFLOAT3 off : { XMFLOAT3{ 0, 0, 0 }, XMFLOAT3{ 0.1f, 0, 0 }, XMFLOAT3{ 0, 0, 0.4f }, XMFLOAT3{ 0.01f, 0.3f, 0 } })
    {
        PhysicsWorld w(Meeting());
        Floor(w);
        const auto a = w.AddCharacter({}, { 0, 0, 0 }), b = w.AddCharacter({}, off);
        CharacterState as, bs;
        float highest = 0.0f;
        for (int i = 0; i < 180; ++i)
        {
            as = w.MoveCharacter(a, {}, kFrame); bs = w.MoveCharacter(b, {}, kFrame);
            highest = std::max({ highest, as.feet.y, bs.feet.y });
        }
        std::printf("  put %.2f %.2f %.2f into another: %.2f apart after 3 s, at most %.2f high, now at %.2f and %.2f\n", off.x, off.y, off.z, Apart(as.feet, bs.feet), highest, as.feet.y, bs.feet.y);
        CHECK(as.feet.y > -0.02f && bs.feet.y > -0.02f && Apart(as.feet, bs.feet) < 3.0f);
        // and whatever became of it, both can walk away
        const XMFLOAT3 from = as.feet;
        for (int i = 0; i < 120; ++i) { as = w.MoveCharacter(a, { .walk = { -3, 0, 0 } }, kFrame); bs = w.MoveCharacter(b, { .walk = { 3, 0, 0 } }, kFrame); }
        CHECK(from.x - as.feet.x > 4.0f && bs.feet.x > 3.0f && Near(as.feet.y, 0.0f) && Near(bs.feet.y, 0.0f) && as.grounded && bs.grounded);
    }
    {
        // from above: it slides off, the one below makes way, and both stand on the ground beside each other
        PhysicsWorld w(Meeting());
        Floor(w);
        const auto a = w.AddCharacter({}, { 0, 0, 0 }), b = w.AddCharacter({}, { 0.1f, 4, 0 });
        CharacterState as, bs;
        for (int i = 0; i < 240; ++i)
        {
            as = w.MoveCharacter(a, {}, kFrame); bs = w.MoveCharacter(b, {}, kFrame);
            CHECK(as.grounded && Near(as.feet.y, 0.0f) && (bs.feet.y > 1.7f || Apart(as.feet, bs.feet) > 0.3f));
        }
        CHECK(bs.grounded && Near(bs.feet.y, 0.0f) && Apart(as.feet, bs.feet) > kWide - 0.01f && std::hypot(as.feet.x, as.feet.z) < 0.7f);
    }
    {
        // ... unless there is no way to make: between four walls it stands on the head, and presses nobody into the ground or a wall
        PhysicsWorld w(Meeting());
        Floor(w);
        for (const float side : { -1.0f, 1.0f }) { w.Add(Box({ 0.5f, 4, 2 }, { side * 0.85f, 4, 0 })); w.Add(Box({ 2, 4, 0.5f }, { 0, 4, side * 0.85f })); }
        const auto a = w.AddCharacter({}, { 0, 0, 0 }), b = w.AddCharacter({}, { 0.03f, 4, 0 });
        CharacterState as, bs;
        for (int i = 0; i < 360; ++i)
        {
            as = w.MoveCharacter(a, { .walk = { 1, 0, 0 } }, kFrame); bs = w.MoveCharacter(b, { .walk = { 0, 0, 1 } }, kFrame);
            CHECK(as.feet.y > -0.01f && as.feet.y < 0.03f && std::max(std::fabs(as.feet.x), std::fabs(as.feet.z)) < 0.06f && std::max(std::fabs(bs.feet.x), std::fabs(bs.feet.z)) < 0.06f && bs.feet.y > 1.7f);
        }
    }
    {
        // both on a lift that goes up fast: neither holds the other
        PhysicsWorld w(Meeting());
        const auto lift = w.Add(Box({ 2, 0.5f, 2 }, { 0, -0.5f, 0 }));
        const auto a = w.AddCharacter({}, { 0, 0, 0 }), b = w.AddCharacter({}, { 0.62f, 0, 0 });
        CharacterState as, bs;
        for (int i = 1; i <= 120; ++i)
        {
            const float up = 0.05f * i, along = 0.02f * i;
            w.MoveTo(lift, { along, -0.5f + up, 0 }, { 0, 0, 0, 1 });
            as = w.MoveCharacter(a, {}, kFrame); bs = w.MoveCharacter(b, {}, kFrame);
            w.FinishMoves();
            CHECK(as.grounded && bs.grounded && Near(as.feet.y, up) && Near(bs.feet.y, up));
        }
        CHECK(Near(as.feet.x, 2.4f, 0.1f) && Near(bs.feet.x, 3.02f, 0.1f));
    }
    {
        // one with its back to a wall is not pushed into it
        PhysicsWorld w(Meeting());
        Floor(w);
        w.Add(Box({ 5, 2, 0.5f }, { 0, 2, 3 }));
        const auto a = w.AddCharacter({}, { 0, 0, 0 }), b = w.AddCharacter({}, { 0, 0, 2.17f });
        CharacterState as, bs;
        for (int i = 0; i < 240; ++i) { as = w.MoveCharacter(a, { .walk = { 0, 0, 6 } }, kFrame); bs = w.MoveCharacter(b, {}, kFrame); }
        CHECK(Near(bs.feet.z, 2.17f, 0.02f) && Apart(as.feet, bs.feet) > kWide - 0.01f && Near(bs.feet.y, 0.0f));
    }
    {
        // nothing but somebody below: no ground to fall to
        PhysicsWorld w(Meeting());
        const auto a = w.AddCharacter({}, { 0, 0, 0 });
        w.AddCharacter({}, { 0, -30, 0 });
        CharacterState s;
        for (int i = 0; i < 60; ++i) s = w.MoveCharacter(a, {}, kFrame);
        CHECK(s.grounded && Near(s.feet.y, 0.0f));
    }
}

static void TestAScene()
{
    L layers = Meeting();
    layers.Add("Enemies");
    Scene scene;
    const auto person = [&](const char* name, const XMFLOAT3& at, const char* layer = "")
    {
        Entity e = scene.CreateEntity(name);
        e.Get<TransformComponent>().position = at;
        e.Add<CharacterControllerComponent>().layer = layer;
        return e;
    };
    Entity ground = scene.CreateEntity("ground");
    ground.Get<TransformComponent>().position = { 0, -0.5f, 0 };
    ColliderComponent c;
    c.shape = ColliderShape::Box; c.size = { 40, 1, 40 };
    ground.Add<ColliderComponent>(c);
    Entity me = person("me", { 0, 0, 0 }), foe = person("foe", { 0, 0, 3 }, "enemies"), mate = person("mate", { 0, 0, 6 });
    Entity hand = scene.CreateEntity("hand");
    scene.SetParent(hand, me);
    Entity crate = scene.CreateEntity("crate");
    crate.Get<TransformComponent>().position = { 5, 0.5f, 0 };
    c.size = { 1, 1, 1 };
    crate.Add<ColliderComponent>(c);
    crate.Add<RigidBodyComponent>();

    ScenePhysics physics;
    physics.Use(layers);
    physics.Begin(scene);
    std::vector<Entity> all{ me, foe, mate };
    const auto frame = [&](const CharacterMove& mine = {})
    {
        physics.Update(scene, kFrame);
        for (Entity e : all)
            if (TransformComponent& t = e.Get<TransformComponent>(); true) t.position = physics.MoveCharacter(e, {}, t.position, e.Id() == me.Id() ? mine : CharacterMove(), kFrame).feet;
        TransformSystem::Update(scene);
    };
    PhysicsHit hit;
    const LayerMask foes = physics.Layers().Mask({ "enemies" }), people = physics.Layers().Mask({ "characters", "enemies" });
    CHECK(!physics.Raycast({ 0, 1, 0 }, { 0, 0, 1 }, 9, hit, people));   // (not before their first step)
    frame();
    const auto struck = [&](LayerMask what, Entity except) { return physics.SweepSphere({ 0, 1, 0 }, 0.2f, { 0, 0, 1 }, 9, hit, what, except) ? physics.EntityOf(scene, hit).Id() : entt::entity(entt::null); };
    const auto seen = [&](LayerMask what, Entity except) { return physics.Raycast({ 0, 1, 0 }, { 0, 0, 1 }, 9, hit, what, except) ? physics.EntityOf(scene, hit).Id() : entt::entity(entt::null); };
    CHECK(struck(foes, {}) == foe.Id() && struck(people, {}) == me.Id() && struck(people, me) == foe.Id() && struck(people, hand) == foe.Id());
    CHECK(seen(foes, {}) == foe.Id() && seen(people, {}) == me.Id() && seen(people, me) == foe.Id() && seen(people, hand) == foe.Id() && seen({}, {}) == entt::null);
    CHECK(struck(physics.Layers().Mask({ "characters" }), hand) == mate.Id());
    // what is no character can be left out, too
    CHECK(physics.Raycast({ 5, 9, 0 }, { 0, -1, 0 }, 50, hit) && physics.EntityOf(scene, hit).Id() == crate.Id());
    CHECK(physics.Raycast({ 5, 9, 0 }, { 0, -1, 0 }, 50, hit, {}, crate) && physics.EntityOf(scene, hit).Id() == ground.Id() && !physics.Raycast({ 9, 9, 0 }, { 0, -1, 0 }, 50, hit, {}, ground));

    for (int i = 0; i < 120; ++i) frame({ .walk = { 0, 0, 3 } });
    CHECK(me.Get<TransformComponent>().position.z < 2.42f && me.Get<TransformComponent>().position.z > 2.3f);
    // on another layer while the game runs, and gone
    foe.Get<CharacterControllerComponent>().layer = "camera";            // (Characters do not meet it)
    for (int i = 0; i < 120; ++i) frame({ .walk = { 0, 0, 3 } });
    CHECK(me.Get<TransformComponent>().position.z < 5.42f && me.Get<TransformComponent>().position.z > 5.3f && !physics.Raycast({ 0, 1, 1 }, { 0, 0, 1 }, 9, hit, foes));
    all.pop_back();
    scene.DestroyEntity(mate);
    for (int i = 0; i < 60; ++i) frame({ .walk = { 0, 0, 3 } });
    CHECK(me.Get<TransformComponent>().position.z > 8.0f);
    physics.End();
    CHECK(!physics.Raycast({ 0, 1, 0 }, { 0, 0, 1 }, 9, hit, people, me));
}

int main()
{
    UseBuiltinComponents();
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "a mask that names layers means their characters",  TestTheMask },
        { "rays and sweeps find them",                        TestTheyAreFound },
        { "what falls passes them",                           TestWhatFallsPassesThem },
        { "none is in its own way",                           TestItIsNotInItsOwnWay },
        { "one stops another",                                TestOneStopsAnother },
        { "a crowd",                                          TestACrowd },
        { "in, on and beside each other",                     TestOddPlaces },
        { "in a scene",                                       TestAScene },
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
