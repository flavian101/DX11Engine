// Measuring on dense and animated models: a point lies on the surface that is drawn, and snaps to a vertex that can be seen. No GPU.
#include "editor/MeasureTool.h"
#include "editor/SurfaceProbe.h"
#include "scene/Ray.h"
#include "core/BusyWork.h"
#include <chrono>
#include <thread>
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/TransformSystem.h"
#include "resources/mesh/IndexData.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 2e-3f) { return std::fabs(a - b) < e; }

static std::shared_ptr<Mesh> Ball(float radius, uint32_t segments)
{
    return std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateSphere("ball", radius, segments)), nullptr);
}

// The same ball with every vertex on bone 0, as an imported character has it.
static std::shared_ptr<Mesh> SkinnedBall(float radius, uint32_t segments)
{
    std::unique_ptr<MeshResource> plain(MeshResource::CreateSphere("plain", radius, segments));
    const VertexData& from = *plain->GetVertexData();
    auto to = std::make_unique<VertexData>(VertexLayout::CreateSkinned());
    to->Resize(from.GetVertexCount());
    for (size_t i = 0; i < from.GetVertexCount(); ++i)
    {
        to->SetAttribute(i, RHI::VertexAttributeType::Position, from.GetAttribute<XMFLOAT3>(i, RHI::VertexAttributeType::Position));
        to->SetAttribute(i, RHI::VertexAttributeType::BlendIndices, XMINT4(0, 0, 0, 0));
        to->SetAttribute(i, RHI::VertexAttributeType::BlendWeights, XMFLOAT4(1, 0, 0, 0));
    }
    auto resource = std::make_shared<MeshResource>("character");
    resource->SetVertexData(std::move(to));
    resource->SetIndexData(std::make_unique<IndexData>(*plain->GetIndexData()));
    return std::make_shared<Mesh>(resource, nullptr);
}

static Entity Add(Scene& scene, const char* name, std::shared_ptr<Mesh> mesh)
{
    Entity e = scene.CreateEntity(name);
    e.Add<MeshRendererComponent>().mesh = std::move(mesh);
    return e;
}

using Answer = SurfaceProbe::Answer;
static Answer Ask(SurfaceProbe& probe, Scene& scene, float x, float y, bool snap, bool wait, XMFLOAT3& p, bool* lagging = nullptr)
{
    SurfaceProbe::Point point;
    const Answer answer = probe.Under(scene, Ray(XMVectorSet(x, y, -10, 1), XMVectorSet(0, 0, 1, 0)), snap, wait, point);
    p = point.position;
    if (lagging) *lagging = point.lagging;
    return answer;
}

static const float kSurface = -std::sqrt(0.5f);        // where a ray along +z at x = y = 0.5 meets a ball of radius 1

static void TestOnAnAnimatedModel()
{
    Scene scene;
    Entity body = Add(scene, "Character", SkinnedBall(1.0f, 64));
    body.Add<SkinnedMeshComponent>();
    XMFLOAT4X4 bone;
    XMStoreFloat4x4(&bone, XMMatrixIdentity());
    body.Add<AnimatorComponent>();
    body.Runtime<AnimatorComponent>().boneMatrices = { bone };
    TransformSystem::Update(scene);
    SurfaceProbe probe;
    XMFLOAT3 p{};
    CHECK(Ask(probe, scene, 0.5f, 0.5f, false, true, p) == Answer::Found);
    std::printf("  animated: z %.3f, the surface is at %.3f\n", p.z, kSurface);
    CHECK(Near(p.z, kSurface, 5e-3f));

    // beside it, inside its box: nothing is there
    CHECK(Ask(probe, scene, 0.95f, 0.95f, false, true, p) == Answer::Nothing);

    // another pose (lifted by 0.5, twice as large; the bones are stored transposed), and the character moved by its Animator's place
    XMStoreFloat4x4(&bone, XMMatrixTranspose(XMMatrixScaling(2, 2, 2) * XMMatrixTranslation(0, 0.5f, 0)));
    body.Runtime<AnimatorComponent>().boneMatrices = { bone };
    body.Get<TransformComponent>().position = { 3, 0, 0 };
    TransformSystem::Update(scene);
    CHECK(Ask(probe, scene, 4.0f, 1.5f, false, true, p) == Answer::Found && Near(p.z, 2.0f * kSurface, 1e-2f));

    // Ctrl: on one of its vertices, as posed (2 from the middle)
    CHECK(Ask(probe, scene, 4.0f, 1.5f, true, true, p) == Answer::Found);
    CHECK(Near(std::sqrt((p.x - 3) * (p.x - 3) + (p.y - 0.5f) * (p.y - 0.5f) + p.z * p.z), 2.0f));
    CHECK(std::fabs(p.x - 4.0f) < 0.15f && std::fabs(p.y - 1.5f) < 0.15f && p.z < 0.0f);
}

// Hovering never waits: "working" until a worker has the first pose, then a playing model answers from a moment ago; a click is exact.
static void TestHoveringDoesNotWait()
{
    Scene scene;
    Entity body = Add(scene, "Character", SkinnedBall(1.0f, 100));
    body.Add<SkinnedMeshComponent>();
    XMFLOAT4X4 bone;
    XMStoreFloat4x4(&bone, XMMatrixIdentity());
    body.Add<AnimatorComponent>();
    body.Runtime<AnimatorComponent>().boneMatrices = { bone };
    TransformSystem::Update(scene);
    SurfaceProbe probe;
    XMFLOAT3 p{};
    CHECK(Ask(probe, scene, 0.5f, 0.5f, false, false, p) == Answer::Working);
    Answer answer = Answer::Working;
    for (int i = 0; i < 1000 && answer == Answer::Working; ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        answer = Ask(probe, scene, 0.5f, 0.5f, false, false, p);
    }
    bool lagging = true;
    CHECK(answer == Answer::Found && Near(p.z, kSurface, 5e-3f));
    CHECK(Ask(probe, scene, 0.5f, 0.5f, false, false, p, &lagging) == Answer::Found && !lagging);

    for (int i = 1; i <= 3; ++i)                                                   // it moves between the questions
    {
        XMStoreFloat4x4(&bone, XMMatrixTranspose(XMMatrixTranslation(0, 0, -0.1f * i)));
        body.Runtime<AnimatorComponent>().boneMatrices = { bone };
        CHECK(Ask(probe, scene, 0.5f, 0.5f, false, false, p, &lagging) == Answer::Found);
        if (i == 1) CHECK(lagging && Near(p.z, kSurface, 5e-3f));                  // the pose before
    }
    CHECK(Ask(probe, scene, 0.5f, 0.5f, false, true, p, &lagging) == Answer::Found && !lagging);                    // a click: in this pose
    CHECK(Near(p.z, kSurface - 0.3f, 5e-3f));

    // it stops: the hovering catches up by itself
    XMStoreFloat4x4(&bone, XMMatrixTranspose(XMMatrixTranslation(0, 0, -0.5f)));
    body.Runtime<AnimatorComponent>().boneMatrices = { bone };
    lagging = true;
    for (int i = 0; i < 1000 && lagging; ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        Ask(probe, scene, 0.5f, 0.5f, false, false, p, &lagging);
    }
    CHECK(!lagging && Near(p.z, kSurface - 0.5f, 5e-3f));
}

static void TestOnADenseModelAtOnce()
{
    Scene scene;
    Add(scene, "Dense", Ball(1.0f, 350));
    TransformSystem::Update(scene);
    SurfaceProbe probe;
    XMFLOAT3 p{};
    CHECK(Ask(probe, scene, 0.5f, 0.5f, false, false, p) == Answer::Working);      // hovering: not the box
    CHECK(Ask(probe, scene, 0.5f, 0.5f, false, true, p) == Answer::Found);         // a click
    std::printf("  dense: z %.3f, the surface is at %.3f\n", p.z, kSurface);
    CHECK(Near(p.z, kSurface, 5e-3f));

    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 100; ++i) Ask(probe, scene, 0.5f + i * 0.001f, 0.5f, true, false, p);
    std::printf("  dense: hovering with Ctrl takes %.3f ms\n",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 100.0);
}

// A plate 1 cm thick: big triangles in front, a fine grid of vertices on its back.
static std::shared_ptr<Mesh> Plate()
{
    std::vector<XMFLOAT3> v = { { -1, -1, 0 }, { -1, 1, 0 }, { 1, 1, 0 }, { 1, -1, 0 } };
    std::vector<uint32_t> idx = { 0, 1, 2, 0, 2, 3 };
    const int n = 40;
    for (int y = 0; y <= n; ++y)
        for (int x = 0; x <= n; ++x) v.push_back({ -1 + 2.0f * x / n, -1 + 2.0f * y / n, 0.01f });
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
        {
            const uint32_t a = 4 + y * (n + 1) + x, b = a + 1, c = a + n + 1, d = c + 1;
            for (uint32_t i : { a, b, c, b, d, c }) idx.push_back(i);
        }
    auto vertices = std::make_unique<VertexData>(VertexLayout::CreateSkinned());
    vertices->Resize(v.size());
    for (size_t i = 0; i < v.size(); ++i) vertices->SetAttribute(i, RHI::VertexAttributeType::Position, v[i]);
    auto indices = std::make_unique<IndexData>(IndexType::UInt32);
    for (size_t i = 0; i < idx.size(); i += 3) indices->AddTriangle(idx[i], idx[i + 1], idx[i + 2]);
    auto resource = std::make_shared<MeshResource>("plate");
    resource->SetVertexData(std::move(vertices));
    resource->SetIndexData(std::move(indices));
    return std::make_shared<Mesh>(resource, nullptr);
}

static void TestSnapsToWhatIsSeen()
{
    Scene scene;
    Add(scene, "Plate", Plate());
    TransformSystem::Update(scene);
    SurfaceProbe probe;
    XMFLOAT3 p{};
    CHECK(Ask(probe, scene, 0.7f, 0.6f, true, true, p) == Answer::Found);
    std::printf("  plate: snapped to (%.3f, %.3f, %.3f), the visible corner is (1, 1, 0)\n", p.x, p.y, p.z);
    CHECK(Near(p.x, 1) && Near(p.y, 1) && Near(p.z, 0));
}

int main()
{
    const struct { const char* name; void (*fn)(); } tests[] = {
        { "measure: on an animated model",         TestOnAnAnimatedModel },
        { "measure: hovering does not wait",       TestHoveringDoesNotWait },
        { "measure: on a dense model, at once",    TestOnADenseModelAtOnce },
        { "measure: snaps to what is seen",        TestSnapsToWhatIsSeen },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll measure tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
