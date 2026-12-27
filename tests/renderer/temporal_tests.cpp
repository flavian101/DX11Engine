// Temporal anti-aliasing without a GPU: the jitter, where the camera of the picture before saw a point, what counts as a cut, and which objects
// moved since a view's last picture (MotionHistory, SceneExtraction's list of them). The pictures themselves: anti_aliasing_tests.
#include "renderer/Core/AntiAliasing.h"
#include "renderer/Passes/TemporalPass.h"
#include "renderer/Systems/MotionHistory.h"
#include "renderer/Systems/SceneExtraction.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/TransformSystem.h"
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace DXEngine;
using namespace DirectX;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static bool Near(float a, float b, float e = 1e-4f) { return std::fabs(a - b) < e; }

static XMFLOAT4X4 View(XMFLOAT3 eye, float yaw, float pitch = 0.0f)
{
    XMFLOAT4X4 v;
    XMStoreFloat4x4(&v, XMMatrixLookToLH(XMLoadFloat3(&eye), XMVector3TransformNormal(XMVectorSet(0, 0, 1, 0), XMMatrixRotationRollPitchYaw(pitch, yaw, 0)), XMVectorSet(0, 1, 0, 0)));
    return v;
}
static XMFLOAT4X4 Perspective(float fov = 0.9f)
{
    XMFLOAT4X4 p;
    XMStoreFloat4x4(&p, XMMatrixPerspectiveFovLH(fov, 1.6f, 0.1f, 2000.0f));
    return p;
}
// Where a camera sees a point of the world: x, y in -1 .. 1, its depth
static XMFLOAT3 Seen(XMFLOAT3 point, const XMFLOAT4X4& view, const XMFLOAT4X4& projection)
{
    XMFLOAT3 out;
    XMStoreFloat3(&out, XMVector3TransformCoord(XMVector3Transform(XMLoadFloat3(&point), XMLoadFloat4x4(&view)), XMLoadFloat4x4(&projection)));
    return out;
}

static void TestSettings()
{
    for (uint32_t i = 0; i < kAntiAliasingCount; ++i)
    {
        const auto method = static_cast<AntiAliasing>(i);
        CHECK(AntiAliasingFrom(AntiAliasingId(method), method == AntiAliasing::Off ? AntiAliasing::Fxaa : AntiAliasing::Off) == method);
    }
    CHECK(AntiAliasingFrom("", AntiAliasing::Fxaa) == AntiAliasing::Fxaa && AntiAliasingFrom("Temporal", AntiAliasing::Off) == AntiAliasing::Off);

    // a new picture weighs as much as each before it, until there are enough: then the old ones fade
    CHECK(TemporalPass::WeightOfNew(0) == 1.0f && Near(TemporalPass::WeightOfNew(1), 0.5f) && Near(TemporalPass::WeightOfNew(3), 0.25f));
    CHECK(TemporalPass::WeightOfNew(1000) == TemporalPass::WeightOfNew(100) && TemporalPass::WeightOfNew(1000) > 0.02f && TemporalPass::WeightOfNew(1000) < 0.15f);
}

// The colour at a pixel's middle, from samples that all lie the jitter off theirs: the nearest counts most, together they count once.
static void TestMiddleWeights()
{
    const std::array<float, 9> centred = TemporalPass::MiddleWeights(0.0f, 0.0f);
    float sum = 0.0f;
    for (float w : centred) sum += w;
    CHECK(Near(sum, 1.0f) && centred[4] > 0.9f && Near(centred[1], centred[7]) && Near(centred[3], centred[5]) && centred[0] < centred[1]);
    CHECK(Near(centred[1] / centred[4], std::exp(-6.0f)));
    // the picture was drawn half a pixel to the left and a quarter up: every sample lies that much right and down of its pixel's middle as seen
    // from there, so the left neighbour's is as near as the pixel's own and the right one's is far
    const std::array<float, 9> off = TemporalPass::MiddleWeights(-0.5f, -0.25f);
    sum = 0.0f;
    for (float w : off) sum += w;
    CHECK(Near(sum, 1.0f) && Near(off[3], off[4]) && off[5] < off[3] * 0.01f && off[1] > off[7]);
}

// A scene drawn smaller than its picture: how big, and that the jitter then gives every pixel of the picture points of its own.
static void TestSmallerScenes()
{
    CHECK(ScaledSide(1920, 1.0f) == 1920 && ScaledSide(1920, 0.5f) == 960 && ScaledSide(1080, 0.67f) == 724 && ScaledSide(1, 0.5f) == 1 && ScaledSide(0, 0.5f) == 0);
    CHECK(ScaledSide(100, 0.0f) == 50 && ScaledSide(100, 7.0f) == 100 && ScaledSide(100, std::nanf("")) == 100);

    CHECK(Temporal::JitterLength(1920, 1920) == Temporal::kJitterLength && Temporal::JitterLength(0, 10) == Temporal::kJitterLength);
    CHECK(Temporal::JitterLength(960, 1920) == 32 && Temporal::JitterLength(1280, 1920) == 18 && Temporal::JitterLength(1, 1920) <= 64);
    for (const float scale : { 0.5f, 0.67f, 0.8f })
    {
        const uint32_t scene = ScaledSide(1200, scale), length = Temporal::JitterLength(scene, 1200);
        const float larger = 1200.0f / scene;
        XMFLOAT2 sum{ 0, 0 };
        for (uint32_t i = 0; i < length; ++i) { const XMFLOAT2 j = Temporal::Jitter(i, length); sum.x += j.x; sum.y += j.y; CHECK(Temporal::Jitter(i + length, length).x == j.x); }
        CHECK(Near(sum.x, 0, 1e-3f) && Near(sum.y, 0, 1e-3f));
        // each pixel of the picture, wherever it lies in the scene's pixels, has a point well inside itself, and all have seen about the same in the end
        float least = 1e9f, most = 0.0f, apart = 0.0f;
        for (int px = 0; px < 12; ++px) for (int py = 0; py < 12; ++py)
        {
            const float x = (px + 0.5f) / larger, y = (py + 0.5f) / larger;
            float seen = 0.0f, near2 = 1e9f;
            for (uint32_t i = 0; i < length; ++i)
            {
                const XMFLOAT2 j = Temporal::Jitter(i, length);
                const float dx = (std::floor(x + j.x) + 0.5f - j.x - x) * larger, dy = (std::floor(y + j.y) + 0.5f - j.y - y) * larger;
                near2 = std::min(near2, dx * dx + dy * dy);
                seen += std::exp(-4.5f * (dx * dx + dy * dy));
            }
            least = std::min(least, seen); most = std::max(most, seen); apart = std::max(apart, std::sqrt(near2));
        }
        std::printf("scale %.2f: %u places, a pixel sees %.2f to %.2f of a round, its nearest point at most %.2f pixels off; enough is %.2f\n", scale, length, least, most, apart, TemporalPass::Enough(scale));
        CHECK(apart < 0.45f && least > most * 0.5f);
        CHECK(TemporalPass::Enough(scale) > least && TemporalPass::Enough(scale) < most * 6.0f);      // more than a round of the jitter, not many
    }
}

static void TestJitter()
{
    XMFLOAT2 sum{ 0, 0 };
    int quarter[4] = {};
    for (uint32_t i = 0; i < Temporal::kJitterLength; ++i)
    {
        const XMFLOAT2 j = Temporal::Jitter(i), again = Temporal::Jitter(i + Temporal::kJitterLength);
        CHECK(std::fabs(j.x) <= 0.5f && std::fabs(j.y) <= 0.5f && j.x == again.x && j.y == again.y);
        for (uint32_t k = 0; k < i; ++k) CHECK(std::hypot(Temporal::Jitter(k).x - j.x, Temporal::Jitter(k).y - j.y) > 0.15f);
        sum.x += j.x; sum.y += j.y;
        ++quarter[(j.x > 0) + 2 * (j.y > 0)];
        const XMFLOAT2 ndc = Temporal::JitterNdc(i, 200, 100);
        CHECK(Near(ndc.x, j.x / 100.0f, 1e-7f) && Near(ndc.y, -j.y / 50.0f, 1e-7f));       // a picture is 2 wide and 2 high in clip space, y up
    }
    CHECK(Near(sum.x, 0) && Near(sum.y, 0));
    for (const int n : quarter) CHECK(n >= 1);
    CHECK(Temporal::JitterNdc(1, 0, 0).x == 0.0f);

    // the whole picture moves by it, whatever the depth, and the depth stays
    XMFLOAT4X4 orthographic;
    XMStoreFloat4x4(&orthographic, XMMatrixOrthographicLH(20, 10, 0.1f, 100));
    const XMFLOAT4X4 view = View({ 1, 2, 3 }, 0.3f);
    for (const XMFLOAT4X4& p : { Perspective(), orthographic })
        for (const XMFLOAT3 point : { XMFLOAT3{ 0, 0, 25 }, XMFLOAT3{ -9, 4, 60 } })
        {
            const XMFLOAT3 a = Seen(point, view, p), b = Seen(point, view, Temporal::Jittered(p, { 0.01f, -0.02f }));
            CHECK(Near(b.x - a.x, 0.01f, 1e-5f) && Near(b.y - a.y, -0.02f, 1e-5f) && Near(a.z, b.z, 1e-6f));
        }
}

static void TestReprojection()
{
    // Far from the middle of the world: single precision alone would be pixels off there
    for (const XMFLOAT3 middle : { XMFLOAT3{ 0, 0, 0 }, XMFLOAT3{ 1500, 40, -900 } })
    {
        const XMFLOAT4X4 before = View(middle, 0.2f), now = View({ middle.x + 0.1f, middle.y, middle.z - 0.15f }, 0.21f, -0.01f);
        const XMFLOAT4X4 lensBefore = Perspective(0.9f), lens = Perspective(0.92f);
        const XMFLOAT4X4 m = Temporal::Reprojection(now, lens, before, lensBefore);
        for (const XMFLOAT3 offset : { XMFLOAT3{ -1, 0.4f, 4 }, XMFLOAT3{ 5, -3, 30 }, XMFLOAT3{ -100, 60, 500 } })
        {
            const XMFLOAT3 point{ middle.x + offset.x, middle.y + offset.y, middle.z + offset.z };
            const XMFLOAT3 s = Seen(point, now, lens), expected = Seen(point, before, lensBefore);
            XMFLOAT3 got;
            XMStoreFloat3(&got, XMVector3TransformCoord(XMLoadFloat3(&s), XMLoadFloat4x4(&m)));
            CHECK(Near(got.x, expected.x, 5e-4f) && Near(got.y, expected.y, 5e-4f));       // half a pixel of 2000
        }
    }
    // a camera that stands still: exactly nothing
    XMFLOAT4X4 identity;
    XMStoreFloat4x4(&identity, XMMatrixIdentity());
    const XMFLOAT4X4 v = View({ 1500, 40, -900 }, 1.0f);
    const XMFLOAT4X4 still = Temporal::Reprojection(v, Perspective(), v, Perspective());
    CHECK(std::memcmp(&still, &identity, sizeof(still)) == 0);
}

static void TestCut()
{
    const XMFLOAT4X4 v = View({ 10, 2, 5 }, 0.5f);
    CHECK(!Temporal::IsCut(v, v));
    CHECK(!Temporal::IsCut(View({ 12, 2, 5 }, 0.7f), v));                                   // fast, but a movement
    CHECK(Temporal::IsCut(View({ 10, 2, 5 }, 2.5f), v) && Temporal::IsCut(View({ 300, 2, 5 }, 0.5f), v));
}

static XMFLOAT4X4 At(float x) { XMFLOAT4X4 m; XMStoreFloat4x4(&m, XMMatrixTranslation(x, 0, 0)); return m; }

static void TestHistory()
{
    MotionHistory h;
    MotionHistory::Previous previous;
    std::vector<XMFLOAT4X4> pose = { At(0), At(1) };
    h.BeginFrame();
    CHECK(!h.Note(1, At(0), nullptr, previous) && !h.Note(2, At(0), &pose, previous));      // new: nothing before
    h.BeginFrame();
    CHECK(!h.Note(1, At(0), nullptr, previous) && !h.Note(2, At(0), &pose, previous));      // stood still
    h.BeginFrame();
    CHECK(h.Note(1, At(3), nullptr, previous) && previous.world._41 == 0.0f && !previous.bones);
    pose[1] = At(2);
    CHECK(h.Note(2, At(0), &pose, previous) && previous.bones && previous.bones->size() == 2 && (*previous.bones)[1]._41 == 1.0f);
    h.BeginFrame();
    CHECK(!h.Note(1, At(3), nullptr, previous));                                            // it stopped; 2 was not drawn
    h.BeginFrame();
    CHECK(!h.Note(2, At(9), &pose, previous));                                              // back in the picture: where it was is not known
    for (int i = 0; i < 2000; ++i) h.BeginFrame();
    h.Note(1, At(3), nullptr, previous);
    CHECK(h.Size() <= 2);
    h.Clear();
    CHECK(h.Size() == 0);
}

static void TestExtraction()
{
    Scene scene;
    const auto cube = std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr);
    const auto add = [&](float x, bool glass)
    {
        Entity e = scene.CreateEntity("Cube");
        e.Get<TransformComponent>().position = { x, 0, 10 };
        auto material = std::make_shared<Material>("m", ShadingModel::Lit);
        if (glass) material->SetBlendMode(RHI::BlendMode::AlphaBlend);
        auto& r = e.Add<MeshRendererComponent>();
        r.mesh = cube;
        r.materials = { material };
        return e;
    };
    add(-2, false);
    Entity mover = add(0, false), glass = add(2, true);

    ExtractionCamera camera;
    camera.view = View({ 0, 0, 0 }, 0);
    camera.projection = Perspective();
    camera.position = { 0, 0, 0 };
    MotionHistory history;
    SceneExtraction extraction;
    BatchQueue q;
    RenderStatistics stats;
    const auto draw = [&]
    {
        TransformSystem::Update(scene);
        history.BeginFrame();
        extraction.Extract(scene, camera, q, stats);
    };
    draw();
    CHECK(q.moved.empty());                                                                 // nobody asks (no temporal anti-aliasing)
    extraction.SetMotion(&history);
    draw(); draw();
    CHECK(q.moved.empty() && q.opaque.size() > 0);
    mover.Get<TransformComponent>().position.x = 0.5f;
    glass.Get<TransformComponent>().position.x = 2.5f;                                      // what is seen through has no place of its own in the picture
    draw();
    CHECK(q.moved.size() == 1);
    if (q.moved.size() == 1)
    {
        const uint32_t first = q.moved[0].firstInstance;
        CHECK(q.moved[0].mesh == cube && first + 2 <= q.instances.size());
        const float a = q.instances[first].world._41, b = q.instances[first + 1].world._41;
        CHECK(Near(a, 0.5f) && Near(b, 0.0f));                                              // now, before
    }
    draw();
    CHECK(q.moved.empty());
}

int main()
{
    TestSettings();
    TestMiddleWeights();
    TestJitter();
    TestSmallerScenes();
    TestReprojection();
    TestCut();
    TestHistory();
    TestExtraction();
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
