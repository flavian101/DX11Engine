// PhysicsWorld without a scene, a window or a GPU: shapes, rays, the ground split into the triangles the terrain draws, and characters
// that walk, climb steps, slide along walls, jump, hit their head and ride lifts.
#include "physics/PhysicsWorld.h"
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

static PhysicsWorld::Body Floor(PhysicsWorld& w, float top = 0.0f)
{
    return w.Add({ .shape = PhysicsShapes::Box({ 50, 0.5f, 50 }), .position = { 0, top - 0.5f, 0 } });
}

static CharacterState Walk(PhysicsWorld& w, PhysicsWorld::Character who, const XMFLOAT3& speed, int frames, float dt = kFrame)
{
    CharacterState s;
    for (int i = 0; i < frames; ++i) s = w.MoveCharacter(who, { .walk = speed }, dt);
    return s;
}

static void TestRays()
{
    PhysicsWorld w;
    w.Add({ .shape = PhysicsShapes::Box({ 1, 2, 3 }), .position = { 10, 0, 0 }, .user = 7 });
    w.Add({ .shape = PhysicsShapes::Sphere(1.0f), .position = { 0, 0, 20 }, .user = 8 });
    CHECK(w.BodyCount() == 2);
    PhysicsHit hit;
    CHECK(w.Raycast({ 0, 0, 0 }, { 5, 0, 0 }, 100.0f, hit));
    CHECK(Near(hit.distance, 9.0f) && hit.user == 7 && Near(hit.normal.x, -1.0f) && Near(hit.point.x, 9.0f));
    CHECK(!w.Raycast({ 0, 0, 0 }, { 1, 0, 0 }, 8.9f, hit));
    CHECK(w.SweepSphere({ 0, 0, 0 }, 0.5f, { 0, 0, 1 }, 100.0f, hit) && Near(hit.distance, 18.5f, 0.01f) && hit.user == 8);
    CHECK(!w.Raycast({ 0, 0, 0 }, { 0, 0, 0 }, 10.0f, hit));

    // a turned body, and triangles seen from both sides
    XMFLOAT4 quarter;
    XMStoreFloat4(&quarter, XMQuaternionRotationRollPitchYaw(0, XM_PIDIV2, 0));
    w.Add({ .shape = PhysicsShapes::Box({ 1, 1, 5 }), .position = { 0, 50, 0 }, .rotation = quarter });
    CHECK(w.Raycast({ -20, 50, 0 }, { 1, 0, 0 }, 100.0f, hit) && Near(hit.distance, 15.0f));
    const PhysicsWorld::Body sheet = w.Add({ .shape = PhysicsShapes::Triangles({ { -5, 0, -5 }, { -5, 0, 5 }, { 5, 0, -5 } }), .position = { 0, 100, 0 } });
    CHECK(w.Raycast({ -2, 110, -2 }, { 0, -1, 0 }, 100.0f, hit) && Near(hit.distance, 10.0f) && Near(hit.normal.y, 1.0f));
    CHECK(w.Raycast({ -2, 90, -2 }, { 0, 1, 0 }, 100.0f, hit) && Near(hit.distance, 10.0f) && Near(hit.normal.y, -1.0f));
    w.Remove(sheet);
    CHECK(!w.Raycast({ -2, 110, -2 }, { 0, -1, 0 }, 20.0f, hit) && w.BodyCount() == 3);
}

static void TestShapesThatCannotBe()
{
    CHECK(!PhysicsShapes::Hull({ { 0, 0, 0 }, { 1, 0, 0 }, { 0, 0, 1 }, { 1, 0, 1 } }));       // flat
    CHECK(!PhysicsShapes::Hull({}));
    CHECK(!PhysicsShapes::Triangles({}));
    CHECK(!PhysicsShapes::Triangles({ { 1, 1, 1 }, { 1, 1, 1 }, { 1, 1, 1 } }));                  // no size
    CHECK(!PhysicsShapes::Box({ NAN, 1, 1 }));
    CHECK(PhysicsShapes::Box({ 0, 1, 1 }));                                                        // no thickness: a very thin one
    PhysicsWorld w;
    CHECK(w.Add({}) == PhysicsWorld::kNone && w.BodyCount() == 0);
    w.Remove(PhysicsWorld::kNone);
}

// The heights of the drawn triangles: a square is cut from its near right to its far left corner (MeshResource::CreateTerrainChunk)
static float DrawnHeight(const std::vector<float>& h, uint32_t columns, float gx, float gz)
{
    const uint32_t c = uint32_t(gx), r = uint32_t(gz);
    const float x = gx - c, z = gz - r;
    const float nearLeft = h[r * columns + c], nearRight = h[r * columns + c + 1], farLeft = h[(r + 1) * columns + c], farRight = h[(r + 1) * columns + c + 1];
    return x + z <= 1.0f ? nearLeft + (nearRight - nearLeft) * x + (farLeft - nearLeft) * z
                         : farRight + (farLeft - farRight) * (1.0f - x) + (nearRight - farRight) * (1.0f - z);
}

static void TestGroundIsTheDrawnGround()
{
    std::mt19937 random(5);
    std::uniform_real_distribution<float> rough(-3.0f, 3.0f), unit(0.0f, 0.999f);
    for (const auto& [columns, rows] : { std::pair(65u, 65u), std::pair(65u, 20u), std::pair(9u, 65u), std::pair(2u, 2u), std::pair(3u, 2u) })
    {
        std::vector<float> h(columns * rows);
        for (float& v : h) v = 10.0f + rough(random);
        PhysicsWorld w;
        CHECK(w.Add({ .shape = PhysicsShapes::Ground(h, columns, rows, 1.5f, 1.5f, { -20, 2, 7 }) }) != PhysicsWorld::kNone);
        float worst = 0.0f;
        for (int i = 0; i < 3000; ++i)
        {
            const float gx = unit(random) * (columns - 1), gz = unit(random) * (rows - 1);
            PhysicsHit hit;
            if (!w.Raycast({ -20 + gx * 1.5f, 100, 7 + gz * 1.5f }, { 0, -1, 0 }, 200.0f, hit)) { worst = 99.0f; break; }
            worst = std::max(worst, std::fabs(100.0f - hit.distance - 2.0f - DrawnHeight(h, columns, gx, gz)));
        }
        std::printf("  ground %u x %u: at most %.4f m off what is drawn\n", columns, rows, worst);
        CHECK(worst < 0.005f);
        PhysicsHit hit;                                                              // and none past its edges
        CHECK(!w.Raycast({ -20.1f, 100, 7.5f }, { 0, -1, 0 }, 200.0f, hit));
        CHECK(!w.Raycast({ -20 + (columns - 1) * 1.5f + 0.1f, 100, 7.5f }, { 0, -1, 0 }, 200.0f, hit));
        CHECK(!w.Raycast({ -19.5f, 100, 7 + (rows - 1) * 1.5f + 0.1f }, { 0, -1, 0 }, 200.0f, hit));
    }
}

static void TestWalkAndWalls()
{
    PhysicsWorld w;
    Floor(w);
    w.Add({ .shape = PhysicsShapes::Box({ 5, 2, 0.1f }), .position = { 0, 2, 5 } });
    const PhysicsWorld::Character who = w.AddCharacter({}, { 0, 1, 0 });
    CharacterState s = Walk(w, who, {}, 60);
    CHECK(s.grounded && Near(s.feet.y, 0.0f) && s.verticalSpeed == 0.0f);
    s = Walk(w, who, { 0, 0, 4 }, 30);
    CHECK(Near(s.feet.z, 2.0f, 0.01f) && Near(s.feet.y, 0.0f));
    CHECK(Near(s.velocity.z, 4.0f, 0.01f) && Near(s.velocity.x, 0.0f, 0.01f) && s.velocity.y == 0.0f);
    s = Walk(w, who, { 0, 0, 4 }, 120);                                              // into the wall: stopped a radius from it
    CHECK(Near(s.feet.z, 4.9f - 0.3f, 0.04f) && s.grounded && Near(s.feet.y, 0.0f));
    CHECK(Near(s.velocity.z, 0.0f, 0.05f));                                          // it wants to, and does not get anywhere
    s = Walk(w, who, { 3, 0, 3 }, 60);                                               // at an angle: slides along it
    CHECK(Near(s.feet.x, 3.0f, 0.1f) && s.feet.z < 4.65f);
    CHECK(Near(s.velocity.x, 3.0f, 0.1f) && Near(s.velocity.z, 0.0f, 0.05f));
    s = Walk(w, who, { 0, 0, 100 }, 60);                                             // however fast
    CHECK(s.feet.z < 4.65f);
    w.RemoveCharacter(who);
    CHECK(!w.MoveCharacter(who, {}, kFrame).grounded);
}

static void TestSteps()
{
    // three steps of 'rise', each a metre deep, from z = 2
    const auto climb = [](float rise, float dt)
    {
        PhysicsWorld w;
        Floor(w);
        for (int i = 0; i < 3; ++i) w.Add({ .shape = PhysicsShapes::Box({ 2, rise * 0.5f * (i + 1), 0.5f }), .position = { 0, rise * 0.5f * (i + 1), 2.5f + i } });
        const PhysicsWorld::Character who = w.AddCharacter({}, { 0, 0, 0 });
        CharacterState s = Walk(w, who, {}, 5);
        float stepped = 0.0f;
        for (float t = 0; t < 1.1f; t += dt) { s = w.MoveCharacter(who, { .walk = { 0, 0, 4 } }, dt); stepped += s.stepped; }
        std::printf("  steps of %.2f m at %.0f frames a second: at height %.2f, z %.2f (stepped %.2f)\n", rise, 1.0f / dt, s.feet.y, s.feet.z, stepped);
        return s;
    };
    for (const float dt : { 1.0f / 30.0f, 1.0f / 60.0f, 1.0f / 240.0f })
    {
        CHECK(Near(climb(0.3f, dt).feet.y, 0.9f, 0.01f));
        CHECK(Near(climb(0.6f, dt).feet.y, 0.0f, 0.01f));                             // too high: a wall
    }
}

// A flight of steps as a building has it: as fast over the ground as on the flat, up, down and across, at any frame rate, without a jerk.
static void TestFlightsOfSteps()
{
    struct Went { float speed, jerk, highest; };
    const auto run = [](float rise, float depth, float speed, float degrees, float dt, bool down, bool mesh = false)
    {
        const int steps = static_cast<int>(6.0f / rise);
        PhysicsWorld w;
        Floor(w);
        std::vector<XMFLOAT3> corners;
        const auto quad = [&](const XMFLOAT3& a, const XMFLOAT3& b, const XMFLOAT3& c, const XMFLOAT3& d)
        { corners.insert(corners.end(), { a, b, c, a, c, d }); };
        for (int i = 0; i < steps && mesh; ++i)
        {
            const float y = rise * i, z = depth * i;
            quad({ -40, y, z }, { -40, y + rise, z }, { 40, y + rise, z }, { 40, y, z });
            quad({ -40, y + rise, z }, { -40, y + rise, z + depth }, { 40, y + rise, z + depth }, { 40, y + rise, z });
        }
        if (mesh) w.Add({ .shape = PhysicsShapes::Triangles(corners) });
        for (int i = 0; i < steps && !mesh; ++i) w.Add({ .shape = PhysicsShapes::Box({ 40, rise * 0.5f * (i + 1), depth * 0.5f }), .position = { 0, rise * 0.5f * (i + 1), depth * (i + 0.5f) } });
        const float length = steps * depth, top = steps * rise;
        w.Add({ .shape = PhysicsShapes::Box({ 40, top * 0.5f, 10 }), .position = { 0, top * 0.5f, length + 10 } });
        const PhysicsWorld::Character who = w.AddCharacter({}, { 0, down ? top : 0.0f, down ? length + 1.0f : -1.0f });
        CharacterState s = Walk(w, who, {}, 5);
        const float a = XMConvertToRadians(degrees), from = down ? length - 0.5f : 0.5f, to = down ? 0.5f : length - 0.5f;
        const XMFLOAT3 walk{ std::sin(a) * speed, 0, std::cos(a) * speed * (down ? -1.0f : 1.0f) };
        float t = 0, began = -1, ended = -1, jerk = 0, highest = 0;
        for (; t < 40.0f && ended < 0; t += dt)
        {
            const float before = s.feet.y;
            s = w.MoveCharacter(who, { .walk = walk }, dt);
            if (down ? s.feet.z < from : s.feet.z > from) { if (began < 0) began = t; jerk = std::max(jerk, std::fabs(s.feet.y - before)); highest = std::max(highest, s.feet.y); }
            if (down ? s.feet.z < to : s.feet.z > to) ended = t;
        }
        return Went{ ended > began ? std::fabs(to - from) / (ended - began) / (std::cos(a) * speed) : 0.0f, jerk, highest };
    };
    for (const bool mesh : { false, true })
    for (const auto& [rise, depth] : { std::pair{ 0.2f, 0.32f }, std::pair{ 0.15f, 0.35f }, std::pair{ 0.25f, 0.25f }, std::pair{ 0.35f, 0.5f } })
        for (const float dt : { 1.0f / 30.0f, 1.0f / 60.0f, 1.0f / 240.0f })
        {
            const Went up = run(rise, depth, 5.2f, 0, dt, false, mesh), slow = run(rise, depth, 1.5f, 0, dt, false, mesh), across = run(rise, depth, 5.2f, 50, dt, false, mesh), down = run(rise, depth, 5.2f, 0, dt, true, mesh);
            std::printf("  %s %.2f x %.2f at %3.0f: up %.2f (jerk %.2f), slowly %.2f, across %.2f, down %.2f (jerk %.2f)\n", mesh ? "mesh " : "boxes", rise, depth, 1.0f / dt, up.speed, up.jerk, slow.speed, across.speed, down.speed, down.jerk);
            for (const Went& went : { up, slow, across, down }) CHECK(went.speed > 0.9f && went.speed < 1.1f);
        }
}

static void TestSlopes()
{
    const auto slope = [](float degrees)
    {
        PhysicsWorld w;
        Floor(w);
        XMFLOAT4 tilt;
        XMStoreFloat4(&tilt, XMQuaternionRotationRollPitchYaw(-XMConvertToRadians(degrees), 0, 0));       // rises towards +z
        w.Add({ .shape = PhysicsShapes::Box({ 10, 0.5f, 30 }), .position = { 0, -0.5f, 5 }, .rotation = tilt });
        const PhysicsWorld::Character who = w.AddCharacter({}, { 0, 0, 0 });
        Walk(w, who, {}, 10);
        const CharacterState walked = Walk(w, who, { 0, 0, 4 }, 180);
        return std::pair(walked, Walk(w, who, {}, 120));
    };
    const auto [up, still] = slope(35.0f);
    CHECK(up.feet.y > 2.0f && up.grounded);
    CHECK(Near(still.feet.y, up.feet.y, 0.01f) && Near(still.feet.z, up.feet.z, 0.01f));   // standing on a slope: it does not creep down
    const auto [steep, after] = slope(65.0f);
    CHECK(steep.feet.y < 0.6f && after.feet.y < 0.6f);
}

static void TestJumpAndCeiling()
{
    PhysicsWorld w;
    Floor(w);
    const PhysicsWorld::Character who = w.AddCharacter({}, { 0, 0, 0 });
    CharacterState s = Walk(w, who, {}, 5);
    float highest = 0.0f;
    int frames = 0;
    s = w.MoveCharacter(who, { .jumpSpeed = 5.0f }, kFrame);
    CHECK(!s.grounded);
    for (; frames < 200 && !s.grounded; ++frames) { s = w.MoveCharacter(who, { .jumpSpeed = 5.0f }, kFrame); highest = std::max(highest, s.feet.y); }
    CHECK(Near(highest, 25.0f / 36.0f, 0.07f) && frames > 25 && frames < 40 && Near(s.feet.y, 0.0f));

    w.Add({ .shape = PhysicsShapes::Box({ 5, 0.1f, 5 }), .position = { 0, 2.1f, 0 } });       // its underside at 2 m: 0.2 m of room
    highest = 0.0f;
    s = w.MoveCharacter(who, { .jumpSpeed = 5.0f }, kFrame);
    for (frames = 0; frames < 200 && !s.grounded; ++frames) { s = w.MoveCharacter(who, {}, kFrame); highest = std::max(highest, s.feet.y); }
    CHECK(highest < 0.21f && frames < 20);                                           // bumped, and came straight down
}

static void TestLift()
{
    PhysicsWorld w;
    Floor(w);
    const PhysicsWorld::Body lift = w.Add({ .shape = PhysicsShapes::Box({ 1, 0.1f, 1 }), .position = { 0, 0.1f, 0 } });
    const PhysicsWorld::Character who = w.AddCharacter({}, { 0, 0.2f, 0 });
    CharacterState s = Walk(w, who, {}, 5);
    float worst = 0.0f, y = 0.1f, x = 0.0f;
    const auto ride = [&](float dy, float dx, int frames)
    {
        for (int i = 0; i < frames; ++i)
        {
            y += dy * kFrame; x += dx * kFrame;
            w.FinishMoves();
            w.MoveTo(lift, { x, y, 0 }, { 0, 0, 0, 1 });
            s = w.MoveCharacter(who, {}, kFrame);
            worst = std::max(worst, std::max(std::fabs(s.feet.y - (y + 0.1f)), std::fabs(s.feet.x - x)));
            CHECK(s.grounded);
        }
    };
    ride(2.0f, 0.0f, 60);
    std::printf("  going up: at most %.4f m off the lift\n", worst);
    CHECK(worst < 0.03f); worst = 0.0f;
    ride(-1.5f, 0.0f, 60);
    std::printf("  going down: at most %.4f m\n", worst);
    CHECK(worst < 0.03f); worst = 0.0f;
    ride(0.0f, 3.0f, 60);
    std::printf("  going sideways: at most %.4f m\n", worst);
    CHECK(worst < 0.03f);
    PhysicsHit hit;
    w.FinishMoves();
    CHECK(w.Raycast({ x, 10, 0 }, { 0, -1, 0 }, 20.0f, hit) && Near(hit.point.y, y + 0.1f));
}

static void TestFloorWhereThereIsNothing()
{
    PhysicsWorld w;                                                                  // an empty world: the height it started at
    const PhysicsWorld::Character who = w.AddCharacter({}, { 0, 1.5f, 0 });
    CharacterState s = Walk(w, who, { 4, 0, 0 }, 60);
    CHECK(s.grounded && Near(s.feet.y, 1.5f) && Near(s.feet.x, 4.0f, 0.05f));
    s = w.MoveCharacter(who, { .jumpSpeed = 5.0f }, kFrame);
    CHECK(!s.grounded && s.feet.y > 1.5f);
    s = Walk(w, who, {}, 60);
    CHECK(s.grounded && Near(s.feet.y, 1.5f));

    // over an edge with solid ground far below it falls there
    w.Add({ .shape = PhysicsShapes::Box({ 5, 0.5f, 5 }), .position = { 20, 1.0f, 0 } });
    w.Add({ .shape = PhysicsShapes::Box({ 50, 0.5f, 50 }), .position = { 40, -20, 0 } });
    w.PlaceCharacter(who, { 20, 1.5f, 0 });
    s = Walk(w, who, { 4, 0, 0 }, 300);
    CHECK(s.grounded && Near(s.feet.y, -19.5f));
}

static void TestSeamsAndSpeed()
{
    // over 16 pieces of rough ground: never stopped or thrown up at a border
    PhysicsWorld w;
    std::vector<PhysicsWorld::BodyDesc> pieces;
    const auto height = [](float x, float z) { return std::sin(x * 0.13f) * 1.5f + std::cos(z * 0.17f) * 1.2f + std::sin(x * 1.1f + z * 0.7f) * 0.06f; };
    for (int i = 0; i < 16; ++i)
    {
        std::vector<float> h(65 * 65);
        for (int r = 0; r < 65; ++r) for (int c = 0; c < 65; ++c) h[r * 65 + c] = height(i * 64.0f + c, float(r));
        pieces.push_back({ .shape = PhysicsShapes::Ground(h, 65, 65, 1.0f, 1.0f, { i * 64.0f, 0, 0 }) });
    }
    CHECK(w.AddMany(pieces).size() == 16 && w.BodyCount() == 16);
    w.OptimizeAfterAdding();
    const PhysicsWorld::Character who = w.AddCharacter({}, { 5, height(5, 32), 32 });
    CharacterState s = Walk(w, who, {}, 30);
    const float from = s.feet.x;
    float slowest = 99.0f, off = 0.0f;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 6000; ++i)
    {
        const float x = s.feet.x;
        s = w.MoveCharacter(who, { .walk = { 8, 0, 0 } }, kFrame);
        slowest = std::min(slowest, (s.feet.x - x) / kFrame);
        off = std::max(off, std::fabs(s.feet.y - height(s.feet.x, s.feet.z)));
        CHECK(s.grounded);
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("  800 m at 8 m/s over 12 borders: slowest %.2f m/s, at most %.3f m off the ground, %.3f ms a move\n", slowest, off, ms / 6000.0);
    CHECK(Near(s.feet.x - from, 800.0f, 8.0f) && slowest > 6.0f && off < 0.15f);
}

int main()
{
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "rays, spheres, both sides of a triangle",       TestRays },
        { "shapes that cannot be made",                     TestShapesThatCannotBe },
        { "the ground is the ground that is drawn",         TestGroundIsTheDrawnGround },
        { "walking, and walls",                             TestWalkAndWalls },
        { "steps",                                          TestSteps },
        { "flights of steps at full speed",                 TestFlightsOfSteps },
        { "slopes",                                         TestSlopes },
        { "jumping, and a ceiling",                         TestJumpAndCeiling },
        { "a lift",                                         TestLift },
        { "a floor where there is nothing",                 TestFloorWhereThereIsNothing },
        { "the borders between pieces of ground",           TestSeamsAndSpeed },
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
