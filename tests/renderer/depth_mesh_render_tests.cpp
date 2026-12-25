// ============================================================================
// depth_mesh_render_tests: the shadows of a mesh's shape alone (DepthMesh, Mesh::GetDepthBuffers) are the shadows of the mesh, to the last bit.
//   - a ball, a box, and a card with a round hole in its picture (its texture coordinates are in the copy), in the sun over a floor: drawn while
//     the copies cannot be made yet, then with them
//   - the shadows are there at all, and the hole lets the light through
//   - a mesh whose levels are made anew gives its copy up and gets another
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0.
// ============================================================================
#include "camera/Camera.h"
#include "core/JobSystem.h"
#include "renderer/Renderer.h"
#include "renderer/Core/RenderView.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/texture/ImageLoader.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <thread>
#include <windows.h>

using namespace DXEngine;
using namespace DirectX;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static constexpr int kSize = 512;

// A white picture with a round hole in the middle
static std::shared_ptr<RHI::ITexture> Holed(RHI::IGraphicsDevice& device)
{
    constexpr int n = 128;
    std::vector<uint8_t> px;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
        {
            const float dx = x - 63.5f, dy = y - 63.5f;
            for (int c = 0; c < 3; ++c) px.push_back(255);
            px.push_back(dx * dx + dy * dy < 36.0f * 36.0f ? 0 : 255);
        }
    PreparedImage image = ImageLoader::PrepareFromRGBA8(std::move(px), n, n, "holed", TextureColorSpace::SRGB);
    return ImageLoader::CreatePrepared(device, image);
}

static const MeshBuffers* WaitFor(const Mesh& mesh, bool texCoords)
{
    const auto start = std::chrono::steady_clock::now();
    while (!mesh.GetDepthBuffers(texCoords) && std::chrono::steady_clock::now() - start < std::chrono::seconds(20)) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    return mesh.GetDepthBuffers(texCoords);
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "depth mesh test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    const auto device = renderer.GetDevice();
    RenderEnvironment e;
    e.ambientColor = { 1, 1, 1 };
    e.ambientIntensity = 0.2f;
    e.toneMapper = ToneMapper::Linear;
    e.bloom.enabled = false;
    e.ambientOcclusion.enabled = false;
    renderer.SetEnvironment(e);

    Scene scene;
    auto camera = std::make_shared<Camera>();
    camera->SetProjectionParams(0.8f, 1.0f, 0.1f, 200.0f);
    camera->SetPosition({ 0, 9, 9 });
    camera->SetRotation({ -0.78f, 0, 0 });
    auto view = renderer.CreateView("depth mesh");
    view->SetSize(kSize, kSize);
    view->SetAntiAliasing(AntiAliasing::Off);

    auto white = MaterialFactory::CreateLitMaterial("white");
    white->SetDiffuseColor({ 1, 1, 1, 1 });
    white->SetRoughness(1.0f);
    auto card = MaterialFactory::CreateCutoutMaterial("card");
    card->SetDiffuseColor({ 1, 1, 1, 1 });
    card->SetRoughness(1.0f);
    card->SetTexture(TextureSlot::Diffuse, Holed(*device));

    const auto add = [&](const std::shared_ptr<Mesh>& mesh, const std::shared_ptr<Material>& look, XMFLOAT3 at)
    {
        Entity thing = SceneFactory::CreateCube(scene, device, "Thing", 1.0f, look);
        thing.Get<MeshRendererComponent>().mesh = mesh;
        thing.Get<TransformComponent>().position = at;
        return thing;
    };
    const auto ball = Mesh::CreateSphere(device, 0.8f, 64);
    const auto sheet = Mesh::CreatePlane(device, 2.4f, 2.4f, 12, 12);          // lies flat, seen by the sun from above; triangles enough to be worth a copy
    add(Mesh::CreatePlane(device, 30.0f, 30.0f, 2, 2), white, { 0, 0, 0 });
    Entity ballThing = add(ball, white, { -2.0f, 1.6f, 0.0f });
    Entity sheetThing = add(sheet, card, { 1.6f, 1.5f, 0.0f });
    add(Mesh::CreateCube(device, 0.8f), white, { 0.0f, 0.4f, -2.5f });
    SceneFactory::CreateDirectionalLight(scene, "Sun", { 0.15f, -1.0f, 0.2f }, { 1, 1, 1 }, 2.0f).Get<LightComponent>().castsShadows = true;

    const auto draw = [&]
    {
        TransformSystem::Update(scene);
        camera->GetViewMatrix4X4();
        camera->GetProjection4X4();
        renderer.Render(*view, &scene, camera);
        std::vector<uint8_t> rgba;
        renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, rgba);
        renderer.Present();
        rgba.resize(static_cast<size_t>(kSize) * kSize * 4);
        return rgba;
    };
    const auto different = [](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b)
    {
        int n = 0;
        for (size_t i = 0; i < a.size(); i += 4) n += a[i] != b[i] || a[i + 1] != b[i + 1] || a[i + 2] != b[i + 2];
        return n;
    };

    // ---- the pool that makes the copies is kept busy: the first picture has only the meshes themselves
    std::atomic<bool> go{ false };
    for (unsigned i = 0; i < JobSystem::Background().WorkerCount(); ++i) JobSystem::Background().Submit([&go] { go.wait(false); });
    draw();
    const std::vector<uint8_t> whole = draw();
    CHECK(!ball->GetDepthBuffers(false) && !sheet->GetDepthBuffers(true));
    go = true;
    go.notify_all();
    const MeshBuffers* shape = WaitFor(*ball, false);
    const MeshBuffers* pictured = WaitFor(*sheet, true);
    CHECK(shape && pictured);
    if (shape && pictured)
    {
        CHECK(shape->GetVertexCount() < ball->GetVertexCount() && shape->GetIndexCount() == ball->GetIndexCount());
        CHECK(shape->GetGPUMemoryUsage() < ball->GetBuffers().GetGPUMemoryUsage() / 2);
    }
    const std::vector<uint8_t> slim = draw();
    const int off = different(whole, slim);
    std::printf("whole meshes against their shapes: %d of %d pixels differ\n", off, kSize * kSize);
    CHECK(off == 0);

    // ---- they do cast: without them the picture is another; and the sheet's hole is light
    ballThing.Get<MeshRendererComponent>().castsShadows = false;
    const int ofBall = different(slim, draw());
    ballThing.Get<MeshRendererComponent>().castsShadows = true;
    sheetThing.Get<MeshRendererComponent>().castsShadows = false;
    const int ofSheet = different(slim, draw());
    sheetThing.Get<MeshRendererComponent>().castsShadows = true;
    sheetThing.Get<MeshRendererComponent>().mesh->SetMaterial(white);
    sheetThing.Get<MeshRendererComponent>().materials.assign(1, white);
    const int ofHole = different(slim, draw());
    std::printf("the ball's shadow changes %d pixels, the sheet's %d, its hole %d\n", ofBall, ofSheet, ofHole);
    CHECK(ofBall > 500 && ofSheet > 500 && ofHole > 500);

    // ---- drawn over everything (no depth test): a marker behind the ground and the ball still shows whole, and so does one that writes no depth before it
    {
        auto marker = MaterialFactory::CreateLitMaterial("marker");
        marker->SetDiffuseColor({ 1, 0, 0, 1 });
        marker->SetEmissiveColor({ 1, 0, 0, 1 });
        marker->GetRenderState().depthTest = RHI::DepthTestMode::None;
        marker->SetCullMode(RHI::CullMode::None);
        const std::vector<uint8_t> without = draw();
        Entity under = add(Mesh::CreateSphere(device, 0.5f, 16), marker, { 0.0f, -3.0f, 0.0f });
        under.Get<MeshRendererComponent>().castsShadows = false;
        const int shown = different(without, draw());
        std::printf("a marker under the floor changes %d pixels\n", shown);
        CHECK(shown > 300);
        scene.DestroyEntity(under);
    }

    // ---- other triangles: another copy
    CHECK(ball->GenerateLods() > 0);
    const MeshBuffers* again = WaitFor(*ball, false);
    CHECK(again && again->GetIndexCount() == ball->GetIndexCount());
    draw();

    // ---- the program ends while copies are still waiting for their turn: they are not made any more (there is no device then)
    std::atomic<bool> end{ false };
    for (unsigned i = 0; i < JobSystem::Background().WorkerCount(); ++i) JobSystem::Background().Submit([&end] { end.wait(false); });
    std::vector<std::shared_ptr<Mesh>> late;
    for (int i = 0; i < 20; ++i)
    {
        late.push_back(Mesh::CreateSphere(device, 1.0f, 64));
        CHECK(!late.back()->GetDepthBuffers(false));
    }
    late.resize(10);                                                             // ... and half of the meshes are gone before that
    view.reset();
    renderer.Shutdown();
    end = true;
    end.notify_all();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    for (const std::shared_ptr<Mesh>& mesh : late) CHECK(!mesh->GetDepthBuffers(false));

    if (fails) { std::printf("%d check(s) failed\n", fails); return 1; }
    std::printf("depth mesh render tests passed\n");
    return 0;
}
