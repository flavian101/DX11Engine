// How closely a Collider follows its model, and what it costs: fewer triangles within a distance, more or fewer wraps, the numbers kept with a shape.
#include "physics/ColliderShapes.h"
#include "physics/PhysicsWorld.h"
#include "physics/ShapeCache.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <thread>

using namespace DXEngine;
using namespace DirectX;
using Corners = std::vector<XMFLOAT3>;

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_failures; } } while (0)

static void Box(Corners& out, const XMFLOAT3& lo, const XMFLOAT3& hi)
{
    const XMFLOAT3 p[8] = { { lo.x, lo.y, lo.z }, { hi.x, lo.y, lo.z }, { hi.x, lo.y, hi.z }, { lo.x, lo.y, hi.z }, { lo.x, hi.y, lo.z }, { hi.x, hi.y, lo.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z } };
    const auto quad = [&](int a, int b, int c, int d) { out.insert(out.end(), { p[a], p[b], p[c], p[a], p[c], p[d] }); };
    quad(0, 1, 2, 3); quad(4, 7, 6, 5);
    for (int i = 0; i < 4; ++i) quad((i + 1) % 4, i, i + 4, (i + 1) % 4 + 4);
}

// a vase two metres high, of 40'000 triangles, as many corners for one place as a drawn model has
static Corners Vase()
{
    Corners vase;
    constexpr int kUp = 100, kRound = 200;
    const auto at = [](int i, int k)
    {
        const float y = 2.0f * i / kUp, r = 0.35f + 0.25f * std::sin(y * 3.0f), a = XM_2PI * (k % kRound) / kRound;
        return XMFLOAT3{ r * std::cos(a), y, r * std::sin(a) };
    };
    for (int i = 0; i < kUp; ++i) for (int k = 0; k < kRound; ++k) vase.insert(vase.end(), { at(i, k), at(i + 1, k), at(i + 1, k + 1), at(i, k), at(i + 1, k + 1), at(i, k + 1) });
    return vase;
}

static void TestSimplified()
{
    const Corners vase = Vase();
    size_t before = vase.size();
    for (const float tolerance : { 0.002f, 0.01f })
    {
        const Corners few = ColliderShapes::Simplified(vase, tolerance);
        CHECK(few.size() % 3 == 0 && few.size() < before && few.size() < vase.size() / (tolerance > 0.005f ? 40 : 8));
        before = few.size();
        // the two stand side by side: every line from outside meets both at (nearly) the same place
        PhysicsWorld exact, simple;
        exact.Add({ .shape = PhysicsShapes::Triangles(vase) });
        simple.Add({ .shape = PhysicsShapes::Triangles(few) });
        std::mt19937 random(3);
        std::uniform_real_distribution<float> any(0.0f, 1.0f);
        float worst = 0.0f;
        for (int i = 0; i < 2000; ++i)
        {
            const float y = 0.05f + 1.9f * any(random), a = XM_2PI * any(random);
            const XMFLOAT3 from{ 3 * std::cos(a), y, 3 * std::sin(a) }, to{ -std::cos(a), 0, -std::sin(a) };
            PhysicsHit one, two;
            CHECK(exact.Raycast(from, to, 3.0f, one) && simple.Raycast(from, to, 3.0f, two));
            worst = std::max(worst, std::fabs(one.distance - two.distance));
        }
        std::printf("  within %.1f cm: %zu of %zu triangles, off %.2f cm at most\n", tolerance * 100, few.size() / 3, vase.size() / 3, worst * 100);
        CHECK(worst < tolerance * 3.5f);
    }
    // nothing is lost of what is made of flat faces, and nothing to do is no harm
    Corners room;
    Box(room, { -4, 0, -4 }, { 4, 3, -3.6f });
    Box(room, { 1, 0, 1 }, { 1.05f, 2, 3 });
    CHECK(ColliderShapes::Simplified(room, 0.01f).size() == room.size());
    CHECK(ColliderShapes::Simplified(vase, 0.0f).size() == vase.size());
    CHECK(ColliderShapes::Simplified({}, 0.01f).empty() && ColliderShapes::Simplified(Corners(3, XMFLOAT3{ 1, 1, 1 }), 0.01f).size() == 3);
    // of a thing of 2 cm a centimetre would leave nothing: a hundredth of its size
    Corners bead = vase;
    for (XMFLOAT3& p : bead) p = { p.x * 0.01f, p.y * 0.01f, p.z * 0.01f };
    CHECK(ColliderShapes::Simplified(bead, 0.01f).size() > 300);
}

static void TestCost()
{
    const Corners vase = Vase();
    const auto cost = [](const Corners& c) { return PhysicsShapes::CostOf(*PhysicsShapes::Triangles(c)); };
    const PhysicsShapes::Cost many = cost(vase), few = cost(ColliderShapes::Simplified(vase, 0.01f));
    CHECK(many.triangles == vase.size() / 3 && many.pieces == 0 && many.crowd >= 5'000 && many.crowd <= many.triangles && many.Heavy());
    CHECK(few.bytes < many.bytes / 10 && few.crowd > 0 && !few.Heavy());
    // as many triangles, spread over a hundred metres: nowhere many
    Corners wide = vase;
    for (XMFLOAT3& p : wide) p = { p.x * 100, p.y * 50, p.z * 100 };
    CHECK(cost(wide).triangles == many.triangles && !cost(wide).Heavy());
    const PhysicsShapes::Cost box = PhysicsShapes::CostOf(*PhysicsShapes::Box({ 1, 1, 1 }));
    CHECK(box.pieces == 1 && box.crowd == 0);
    std::vector<PhysicsShapes::Part> parts(3, { PhysicsShapes::Box({ 1, 1, 1 }) });
    CHECK(PhysicsShapes::CostOf(*PhysicsShapes::Together(parts)).pieces == 3);
}

static std::shared_ptr<Mesh> MeshOf(const Corners& corners)
{
    auto resource = std::make_shared<MeshResource>("detail");
    VertexLayout layout;
    layout.Position();
    layout.Finalize();
    auto vertices = std::make_unique<VertexData>(layout);
    vertices->Resize(corners.size());
    auto indices = std::make_unique<IndexData>(IndexType::UInt32);
    for (size_t i = 0; i < corners.size(); ++i)
    {
        vertices->SetAttribute(i, RHI::VertexAttributeType::Position, corners[i]);
        indices->AddIndex(static_cast<uint32_t>(i));
    }
    resource->SetVertexData(std::move(vertices));
    resource->SetIndexData(std::move(indices));
    return std::make_shared<Mesh>(resource, nullptr);
}

static void TestCollider()
{
    Scene scene;
    Entity e = scene.CreateEntity("Vase");
    e.Add<MeshRendererComponent>().mesh = MeshOf(Vase());
    ColliderComponent c;
    CHECK(c.tolerance > 0.0f && c.mostPieces == 16);
    e.Add<ColliderComponent>(c);
    TransformSystem::Update(scene);
    const auto plan = [&](const ColliderComponent& with)
    {
        ColliderShapes::Pose pose;
        CHECK(ColliderShapes::PoseOf(e.Get<TransformComponent>().world, pose));
        return ColliderShapes::PlanFor(scene, e, with, pose);
    };
    ColliderComponent exact = c, wraps = c, moreWraps = c, hull = c, hull2 = c;
    exact.tolerance = 0.0f;
    wraps.shape = moreWraps.shape = ColliderShape::Pieces;
    moreWraps.mostPieces = 40;
    hull.shape = hull2.shape = ColliderShape::Hull;
    hull2.mostPieces = 3; hull2.tolerance = 0.5f;
    CHECK(!(exact == c) && !(moreWraps == wraps));
    CHECK(plan(exact).Key() != plan(c).Key() && plan(wraps).Key() != plan(moreWraps).Key() && plan(hull).Key() == plan(hull2).Key());        // (what a hull does not use does not make another one)

    ShapeCache& cache = ShapeCache::Get();
    size_t made = 0;
    cache.Make({ plan(c), plan(exact), plan(wraps), plan(moreWraps) }, &made);
    CHECK(made == 4);
    const auto of = [&](const ColliderComponent& with) { return cache.CostOf(plan(with)); };
    CHECK(of(c) && of(exact) && of(wraps) && of(moreWraps));
    if (!of(c) || !of(exact) || !of(wraps) || !of(moreWraps)) return;
    CHECK(of(c)->drawn == 40'000 && of(c)->cost.triangles < 1'000 && !of(c)->cost.Heavy() && of(exact)->cost.triangles == 40'000 && of(exact)->cost.Heavy() && of(c)->makeMs > 0.0f);
    CHECK(of(wraps)->cost.pieces > 1 && of(wraps)->cost.pieces <= 16 && of(moreWraps)->cost.pieces > of(wraps)->cost.pieces && of(moreWraps)->cost.pieces <= 40);
    // not made yet: asked for, and there a moment later
    CHECK(!of(hull));
    for (int i = 0; i < 500 && !of(hull); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(of(hull) && of(hull)->cost.pieces == 1 && !of(hull)->none);

    // a character that walks against it is stopped where it was before, and quickly
    const auto walk = [&](const ColliderComponent& with, double& slowest)
    {
        PhysicsWorld world;
        world.Add({ .shape = cache.Make({ plan(with) })[0] });
        world.Add({ .shape = PhysicsShapes::Box({ 20, 0.5f, 20 }, { 0, -0.5f, 0 }) });
        const auto who = world.AddCharacter({}, { 2, 0, 0 });
        CharacterState at;
        for (int i = 0; i < 60; ++i)
        {
            const auto began = std::chrono::steady_clock::now();
            at = world.MoveCharacter(who, { .walk = { -3, 0, 0 } }, 1 / 60.0f);
            slowest = std::max(slowest, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count());
        }
        return at.feet;
    };
    double quick = 0, slow = 0;
    const XMFLOAT3 a = walk(c, quick), b = walk(exact, slow);
    // (head-on against a round thing it slides off to one side or the other: how far from its middle is what counts)
    const float awayA = std::hypot(a.x, a.z), awayB = std::hypot(b.x, b.z);
    std::printf("  a character against it: %.2f ms a step at most, %.2f with the exact triangles; stopped %.3f and %.3f m from its middle\n", quick, slow, awayA, awayB);
    CHECK(std::fabs(awayA - awayB) < 0.04f && awayA > 0.88f && awayA < 0.98f);       // (0.6 the vase's belly, 0.3 the character)
}

int main()
{
    TestSimplified();
    TestCost();
    TestCollider();
    std::printf("collider_detail_tests: %d failures\n", g_failures);
    return g_failures ? 1 : 0;
}
