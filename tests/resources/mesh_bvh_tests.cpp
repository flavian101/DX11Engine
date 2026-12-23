// MeshBvh: a mesh's triangles in a tree of boxes, for rays (picking, placing on surfaces). The tree must find exactly the triangle a
// test of every triangle finds; it keeps to the sides it is told; a mesh drops its tree when it changes; a big mesh's tree is built on a
// worker while picking goes on with the mesh's box, and says so on the loading bar (BusyWork). No GPU.
#include "core/BusyWork.h"
#include "core/LoadProgress.h"
#include "resources/mesh/MeshBvh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/mesh/Mesh.h"
#include "scene/Components.h"
#include "scene/Ray.h"
#include "scene/Scene.h"
#include "scene/ScenePicking.h"
#include "scene/TransformSystem.h"
#include <DirectXCollision.h>
#include <DirectXMath.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <thread>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

// every triangle, the old way: the nearest t, or a negative number
static float BruteForce(const std::vector<MeshBvh::Triangle>& tris, FXMVECTOR origin, FXMVECTOR direction)
{
    float best = -1.0f;
    for (const MeshBvh::Triangle& t : tris)
    {
        float d = 0.0f;
        if (TriangleTests::Intersects(origin, direction, XMLoadFloat3(&t.a), XMLoadFloat3(&t.b), XMLoadFloat3(&t.c), d) && d > 1e-6f
            && (best < 0.0f || d < best)) best = d;
    }
    return best;
}

static void TestTheTreeFindsWhatEveryTriangleFinds()
{
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> place(-10.0f, 10.0f), jitter(-1.0f, 1.0f);
    std::vector<MeshBvh::Triangle> tris;
    for (int i = 0; i < 3000; ++i)
    {
        const XMFLOAT3 c{ place(rng), place(rng), place(rng) };
        tris.push_back({ { c.x + jitter(rng), c.y + jitter(rng), c.z + jitter(rng) },
                         { c.x + jitter(rng), c.y + jitter(rng), c.z + jitter(rng) },
                         { c.x + jitter(rng), c.y + jitter(rng), c.z + jitter(rng) }, 0 });
    }
    const std::shared_ptr<const MeshBvh> bvh = MeshBvh::Build(tris);
    CHECK(bvh && bvh->TriangleCount() == tris.size() && bvh->NodeCount() > 1);

    int hits = 0, agree = 0;
    const int rays = 2000;
    for (int i = 0; i < rays; ++i)
    {
        const XMVECTOR origin = XMVectorSet(place(rng) * 2.0f, place(rng) * 2.0f, place(rng) * 2.0f, 1.0f);
        const XMVECTOR toward = XMVectorSet(place(rng) * 0.5f, place(rng) * 0.5f, place(rng) * 0.5f, 1.0f);
        const XMVECTOR direction = XMVector3Normalize(toward - origin);
        const float expected = BruteForce(tris, origin, direction);
        MeshBvh::Hit hit;
        const bool found = bvh->Raycast(origin, direction, FLT_MAX, nullptr, 0, hit);
        if (expected >= 0.0f) ++hits;
        if (found == (expected >= 0.0f) && (!found || std::fabs(hit.t - expected) < 1e-3f)) ++agree;
    }
    CHECK(hits > rays / 10);                              // (the test means something: many rays hit)
    CHECK(agree == rays);

    // a limit: nothing beyond it
    const XMVECTOR origin = XMVectorSet(0, 0, -50, 1), direction = XMVectorSet(0, 0, 1, 0);
    const float all = BruteForce(tris, origin, direction);
    MeshBvh::Hit hit;
    if (all > 0.0f)
    {
        CHECK(!bvh->Raycast(origin, direction, all * 0.99f, nullptr, 0, hit));
        CHECK(bvh->Raycast(origin, direction, all * 1.01f, nullptr, 0, hit) && std::fabs(hit.t - all) < 1e-3f);
    }
}

static void TestItKeepsToTheSidesItIsTold()
{
    // one triangle in the plane z = 0; cross(b - a, c - a) points to -z, so it faces a ray going +z (from z < 0)
    const MeshBvh::Triangle t{ { -1, -1, 0 }, { 0, 1, 0 }, { 1, -1, 0 }, 0 };
    XMFLOAT3 n;
    XMStoreFloat3(&n, XMVector3Cross(XMLoadFloat3(&t.b) - XMLoadFloat3(&t.a), XMLoadFloat3(&t.c) - XMLoadFloat3(&t.a)));
    CHECK(n.z < 0.0f);
    const std::shared_ptr<const MeshBvh> bvh = MeshBvh::Build(std::vector<MeshBvh::Triangle>{ t });
    const XMVECTOR front = XMVectorSet(0, 0, -5, 1), back = XMVectorSet(0, 0, 5, 1);
    const XMVECTOR forward = XMVectorSet(0, 0, 1, 0), backward = XMVectorSet(0, 0, -1, 0);
    MeshBvh::Hit hit;
    const uint8_t frontOnly = 1, backOnly = 2, both = 3;
    CHECK(bvh->Raycast(front, forward, FLT_MAX, &frontOnly, 1, hit) && std::fabs(hit.t - 5.0f) < 1e-4f);
    CHECK(!bvh->Raycast(front, forward, FLT_MAX, &backOnly, 1, hit));
    CHECK(!bvh->Raycast(back, backward, FLT_MAX, &frontOnly, 1, hit));
    CHECK(bvh->Raycast(back, backward, FLT_MAX, &backOnly, 1, hit));
    CHECK(bvh->Raycast(back, backward, FLT_MAX, &both, 1, hit));
    CHECK(bvh->Raycast(back, backward, FLT_MAX, nullptr, 0, hit));
    CHECK(!bvh->Raycast(front, backward, FLT_MAX, nullptr, 0, hit));             // pointing away
}

static void TestAMeshDropsItsTreeWhenItChanges()
{
    std::unique_ptr<MeshResource> sphere(MeshResource::CreateSphere("ball", 1.0f, 16));
    const std::shared_ptr<const MeshBvh> first = sphere->GetBvh();
    CHECK(first && first->TriangleCount() == sphere->GetIndexData()->GetIndexCount() / 3);
    CHECK(sphere->GetBvh() == first);                     // kept
    std::unique_ptr<MeshResource> other(MeshResource::CreateSphere("other", 2.0f, 8));
    auto indices = std::make_unique<IndexData>(*other->GetIndexData());
    sphere->SetIndexData(std::move(indices));
    const std::shared_ptr<const MeshBvh> second = sphere->GetBvh();
    CHECK(second && second != first && second->TriangleCount() == other->GetIndexData()->GetIndexCount() / 3);
}

static void TestABigMeshIsPreparedOnAWorker()
{
    // a sphere of about 120 000 triangles: more than kBvhInlineTriangles
    Scene scene;
    Entity ball = scene.CreateEntity("Ball");
    auto& renderer = ball.Add<MeshRendererComponent>();
    renderer.mesh = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateSphere("big ball", 5.0f, 350)), nullptr);
    TransformSystem::Update(scene);
    const MeshResource& resource = *renderer.mesh->GetResource();
    CHECK(resource.GetIndexData()->GetIndexCount() / 3 > MeshResource::kBvhInlineTriangles);

    // a ray past the ball, through a corner of its box: while the tree is being built, the box is what it meets
    const Ray corner(XMVectorSet(4.8f, 4.8f, -20.0f, 1.0f), XMVectorSet(0, 0, 1, 0));
    const PickResult early = ScenePicking::Raycast(scene, corner);
    const bool building = resource.IsBvhBuilding();
    bool shown = false;
    for (const BusyWork::Item& item : BusyWork::Now()) shown |= item.label.find("big ball") != std::string::npos;
    if (building)
    {
        CHECK(early.entity == ball);                      // its box
        CHECK(shown);                                     // the loading bar says what is going on
    }
    CHECK(resource.GetBvh() != nullptr);                  // (waits for the worker)
    CHECK(!resource.IsBvhBuilding());
    CHECK(!ScenePicking::Raycast(scene, corner));         // now exactly: the corner of the box is not the ball
    const PickResult through = ScenePicking::Raycast(scene, Ray(XMVectorSet(0, 0, -20, 1), XMVectorSet(0, 0, 1, 0)));
    CHECK(through.entity == ball && std::fabs(through.distance - 15.0f) < 0.05f);

    // the task is gone once the tree is there
    for (int i = 0; i < 100 && !BusyWork::Now().empty(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(BusyWork::Now().empty());
}

static void TestBusyWorkAndLoadProgress()
{
    {
        auto task = BusyWork::Start("Baking");
        task->Progress(3, 10);
        const auto now = BusyWork::Now();
        CHECK(now.size() == 1 && now[0].label == "Baking" && now[0].done == 3 && now[0].total == 10);
        auto copy = task;
        task.reset();
        CHECK(BusyWork::Now().size() == 1);               // held by the copy (as a job holds it)
    }
    CHECK(BusyWork::Now().empty());

    // a load inside a load: "finished" only when the outer one ends
    std::vector<std::string> heard;
    LoadProgress::SetListener([&](const std::string& what, size_t, size_t total) { heard.push_back(what.empty() && total == 0 ? "<finished>" : what); });
    {
        LoadProgress::Scope scene("loading the scene");
        {
            LoadProgress::Scope model("reading ship.gltf");
            LoadProgress::Report("loading the textures", 1, 2);
            LoadProgress::Finished();                     // an old-style call inside: ignored
        }
        LoadProgress::Report("loading the scene", 5, 9);
    }
    const std::vector<std::string> before = heard;

    // held until a frame is drawn: what loads meanwhile does not take the bar away
    heard.clear();
    {
        LoadProgress::Scope scene("opening 'Island'");
        LoadProgress::HoldUntilDrawn("opening 'Island'");
    }
    CHECK(std::count(heard.begin(), heard.end(), "<finished>") == 0);
    { LoadProgress::Scope late("preparing the shaders"); }
    CHECK(std::count(heard.begin(), heard.end(), "<finished>") == 0 && heard.back() == "opening 'Island'");
    LoadProgress::FrameDone();                            // (the frame it was asked in: only part of one)
    CHECK(std::count(heard.begin(), heard.end(), "<finished>") == 0);
    LoadProgress::FrameDone();
    CHECK(std::count(heard.begin(), heard.end(), "<finished>") == 1 && heard.back() == "<finished>");
    LoadProgress::FrameDone();                            // every later frame: nothing
    CHECK(std::count(heard.begin(), heard.end(), "<finished>") == 1);
    heard = before;
    LoadProgress::SetListener({});
    const std::vector<std::string> expected = { "loading the scene", "reading ship.gltf", "loading the textures", "loading the scene", "loading the scene", "<finished>" };    // (said again as the part inside ends)
    CHECK(heard == expected);
}

int main()
{
    const struct { const char* name; void (*fn)(); } tests[] = {
        { "bvh: finds what testing every triangle finds", TestTheTreeFindsWhatEveryTriangleFinds },
        { "bvh: keeps to the sides it is told",           TestItKeepsToTheSidesItIsTold },
        { "bvh: a mesh drops its tree when it changes",   TestAMeshDropsItsTreeWhenItChanges },
        { "bvh: a big mesh is prepared on a worker",      TestABigMeshIsPreparedOnAWorker },
        { "busy work and load progress",                  TestBusyWorkAndLoadProgress },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll mesh bvh tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
