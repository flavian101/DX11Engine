// ============================================================================
// material_graph_render_tests: what a material's node graph (resources/material/graph) does to the picture.
//   - a graph that hands on what the material says changes no pixel, in every kind of surface; nor does one that does nothing
//   - a glow goes up and down with the time; a value of one material is a value of that material, and makes no shader
//   - a graph that is wrong keeps the last picture
//   - a dissolve: the holes of the shadow are the holes of the sheet, and they move with the amount
//   - one that is made aside gives the same picture as one that is waited for
//   - in motion with temporal anti-aliasing (MotionPass draws the holes, too)
// It makes many shaders, so it is three runs: the first three points, "--holes-and-glass" for the first one in the other kinds of surface, "--dissolve" for the rest.
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0.
// ============================================================================
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "renderer/ShaderCache.h"
#include "renderer/Core/RenderView.h"
#include "RHI/GraphicsDevice.h"
#include "RHI/D3D11/ShaderBytecodeCache.h"
#include "resources/material/Material.h"
#include "resources/material/graph/MaterialGraphAsset.h"
#include "resources/material/graph/MaterialGraphNodes.h"
#include "resources/mesh/Mesh.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <thread>
#include <windows.h>

using namespace DXEngine;
using namespace DirectX;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static constexpr int   kSize = 512;
static constexpr float kAcross = 12.0f, kHigh = 60.0f;                  // metres of the ground in the picture: seen straight from above, x to the left and z down (the camera looks along its own -Z)

using Picture = std::vector<uint8_t>;
static int Different(const Picture& a, const Picture& b)
{
    int n = 0;
    for (size_t i = 0; i < a.size(); i += 4) n += a[i] != b[i] || a[i + 1] != b[i + 1] || a[i + 2] != b[i + 2];
    return n;
}

static int Furthest(const Picture& a, const Picture& b)     // the largest difference of a channel
{
    int most = 0;
    for (size_t i = 0; i < a.size(); ++i) if (i % 4 != 3) most = (std::max)(most, std::abs(a[i] - b[i]));
    return most;
}

// The same picture? If not, it says where they differ.
static bool Same(const Picture& a, const Picture& b)
{
    int left = kSize, right = -1, top = kSize, bottom = -1;
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x)
        {
            const size_t i = (static_cast<size_t>(y) * kSize + x) * 4;
            if (a[i] == b[i] && a[i + 1] == b[i + 1] && a[i + 2] == b[i + 2]) continue;
            left = (std::min)(left, x); right = (std::max)(right, x); top = (std::min)(top, y); bottom = (std::max)(bottom, y);
        }
    if (right < 0) return true;
    std::printf("    %d pixels differ, by %d at most, in %d..%d x %d..%d\n", Different(a, b), Furthest(a, b), left, right, top, bottom);
    return false;
}

// ... but for the dither of the finished picture (Tonemap.ps.hlsl). Its random numbers round another way for a few frames now and then, in one pixel of a hundred and by a
// step or two, with nothing changed and no graph anywhere: 400 equal frames of the plain ground had 5 such ones.
static bool Nearly(const Picture& a, const Picture& b) { return (Furthest(a, b) <= 2 && Different(a, b) < kSize * kSize / 50) || Same(a, b); }

static MaterialGraph HandsOn()                             // the material's own words, through nodes, back into the material
{
    MaterialGraph g = MaterialGraph::Empty();
    const uint32_t own = g.Add("Material", 0, 0), normal = g.Add("Normal", 0, 0), out = g.Output()->id;
    g.Link(own, 0, out, GraphNodes::BaseColour);
    g.Link(own, 1, out, GraphNodes::Glow);
    g.Link(own, 2, out, GraphNodes::Opacity);
    g.Link(own, 3, out, GraphNodes::Roughness);
    g.Link(own, 4, out, GraphNodes::Metallic);
    g.Link(normal, 0, out, GraphNodes::Normal);
    return g;
}

struct DissolveGraph { MaterialGraph graph; uint32_t amount; };
static DissolveGraph Dissolves()
{
    DissolveGraph d{ MaterialGraph::Empty(), 0 };
    d.amount = d.graph.Add("Number", 0, 0);
    d.graph.Find(d.amount)->name = "Amount";
    d.graph.Find(d.amount)->values[0].x = 0.5f;
    const uint32_t node = d.graph.Add("Dissolve", 0, 0);
    d.graph.Find(node)->values[2].x = 4.0f;               // few and big holes
    d.graph.Link(d.amount, 0, node, 0);
    d.graph.Link(node, 0, d.graph.Output()->id, GraphNodes::Opacity);
    return d;
}

static std::string g_look;                               // "--look <folder>": every picture that a check is about, to be looked at
static void Look(const char* name, const Picture& picture)
{
    if (g_look.empty()) return;
    static int number = 0;
    char head[32];
    std::snprintf(head, sizeof head, "%02d ", number++);
    std::ofstream out(g_look + "/" + head + name + ".ppm", std::ios::binary);
    out << "P6\n" << kSize << " " << kSize << "\n255\n";
    for (size_t i = 0; i < picture.size(); i += 4) out.write(reinterpret_cast<const char*>(&picture[i]), 3);
}

int main(int argc, char** argv)
{
    bool dissolve = false, glass = false;
    for (int i = 1; i < argc; ++i)
    {
        if (std::string(argv[i]) == "--dissolve") dissolve = true;
        else if (std::string(argv[i]) == "--holes-and-glass") glass = true;
        else if (std::string(argv[i]) == "--look" && i + 1 < argc) { g_look = std::filesystem::absolute(argv[++i]).string(); std::filesystem::create_directories(g_look); }
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "material graph test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    const auto device = renderer.GetDevice();
    const auto shaders = renderer.GetShaderCache();
    RenderEnvironment e;
    e.ambientColor = { 1, 1, 1 };
    e.ambientIntensity = 0.1f;
    e.toneMapper = ToneMapper::Linear;
    e.bloom.enabled = false;
    renderer.SetEnvironment(e);

    Scene scene;
    auto camera = std::make_shared<Camera>();
    camera->SetProjectionParams(2.0f * std::atan(kAcross * 0.5f / kHigh), 1.0f, 1.0f, 70.0f);     // (nearly without perspective)
    camera->SetPosition({ 0, kHigh, 0 });
    camera->SetRotation({ -XM_PIDIV2, 0, 0 });
    auto view = renderer.CreateView("material graph");
    view->SetSize(kSize, kSize);
    view->SetAntiAliasing(AntiAliasing::Off);
    view->SetFixedExposure(0.0f);                          // (an eye that gets used to the light is another picture in each frame)

    auto white = MaterialFactory::CreateLitMaterial("white");
    white->SetDiffuseColor({ 1, 1, 1, 1 });
    white->SetRoughness(1.0f);
    const auto add = [&](const std::shared_ptr<Mesh>& mesh, const std::shared_ptr<Material>& look, XMFLOAT3 at)
    {
        Entity thing = SceneFactory::CreateCube(scene, device, "Thing", 1.0f, look);
        thing.Get<MeshRendererComponent>().mesh = mesh;
        thing.Get<TransformComponent>().position = at;
        return thing;
    };
    const auto ball = Mesh::CreateSphere(device, 1.6f, 48);
    const auto sheet = Mesh::CreatePlane(device, 4.0f, 4.0f, 2, 2);
    add(Mesh::CreatePlane(device, 40.0f, 40.0f, 2, 2), white, { 0, 0, 0 });
    Entity thing = add(ball, white, { -2.5f, 2.0f, 0.0f });
    SceneFactory::CreateDirectionalLight(scene, "Sun", { 2.2f, -1.0f, 0.0f }, { 1, 1, 1 }, 4.0f).Get<LightComponent>().castsShadows = true;

    float time = 0.0f;
    const auto draw = [&]
    {
        renderer.SetTime(time);
        TransformSystem::Update(scene);
        camera->GetViewMatrix4X4();
        camera->GetProjection4X4();
        renderer.Render(*view, &scene, camera);
        Picture rgba;
        device->ReadTexture(view->GetTexture(), 0, 0, rgba);
        renderer.Present();
        rgba.resize(static_cast<size_t>(kSize) * kSize * 4);
        return rgba;
    };
    const auto look = [&](const std::shared_ptr<Material>& material) { thing.Get<MeshRendererComponent>().materials.assign(1, material); };
    const auto at = [&](const Picture& picture, float x, float z, float height = 0.0f) -> const uint8_t*
    {
        x *= kHigh / (kHigh - height);
        z *= kHigh / (kHigh - height);
        const int px = static_cast<int>((0.5f - x / kAcross) * kSize), py = static_cast<int>((0.5f + z / kAcross) * kSize);
        return &picture[(static_cast<size_t>(py) * kSize + px) * 4];
    };
    const auto made = [] { return RHI::ShaderBytecodeCache::GetStats().compiled + RHI::ShaderBytecodeCache::GetStats().read; };
    // The shadows get a copy of a mesh of their own as soon as a worker has made it, and the edges are a little different then: not in the middle of a comparison.
    for (const bool pictured : { false, true })
        for (int i = 0; i < 5000 && !ball->GetDepthBuffers(pictured); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    draw();

    // ---- nothing changed: no pixel is
    if (!dissolve)
    {
        struct Kind { const char* name; std::shared_ptr<Material> material; };
        const Kind all[] = { { "lit", MaterialFactory::CreateLitMaterial() }, { "unlit", MaterialFactory::CreateUnlitMaterial() }, { "emissive", MaterialFactory::CreateEmissiveMaterial() },
                               { "cut-out", MaterialFactory::CreateCutoutMaterial() }, { "see-through", MaterialFactory::CreateTransparentMaterial() }, { "glass", MaterialFactory::CreateGlassMaterial() } };
        for (const Kind& kind : glass ? std::span(all).subspan(3) : std::span(all).first(3))
        {
            kind.material->SetDiffuseColor({ 0.8f, 0.4f, 0.2f, 0.6f });
            kind.material->SetEmissiveColor({ 0.05f, 0.1f, 0.3f, 1.0f });
            kind.material->SetRoughness(0.4f);
            kind.material->SetMetallic(0.3f);
            look(kind.material);
            // Not a pixel is another; a few tries, because of the dither (see 'Nearly').
            const auto same = [&](const std::shared_ptr<MaterialGraphAsset>& graph, bool another)
            {
                draw();
                Picture plain, through;
                for (int round = 0; round < 8; ++round)
                {
                    kind.material->SetGraph(nullptr);
                    plain = draw();
                    const uint32_t before = made();
                    kind.material->SetGraph(graph);
                    through = draw();
                    if (round == 0) CHECK((made() > before) == another);
                    if (Different(plain, through) == 0) return true;
                }
                Look(kind.name, plain);
                Look("through a graph", through);
                return Nearly(plain, through);
            };
            const bool nothing = same(std::make_shared<MaterialGraphAsset>(), false);              // an empty graph: not even another shader
            const bool handed = same(std::make_shared<MaterialGraphAsset>(HandsOn()), true);
            std::printf("%s, handed through a graph: %s\n", kind.name, handed ? "the same" : "ANOTHER PICTURE");
            CHECK(nothing && handed);
        }
    }

    // ---- a glow that comes and goes; a value of its own
    if (!dissolve && !glass)
    {
        MaterialGraph g = MaterialGraph::Empty();
        const uint32_t colour = g.Add("Colour", 0, 0), wave = g.Add("Wave", 0, 0), times = g.Add("Multiply", 0, 0);
        g.Find(colour)->name = "Glow colour";                                           // (only a named one can be another in each material)
        g.Find(colour)->values[0] = { 0.0f, 0.8f, 0.0f, 1.0f };
        g.Find(wave)->values[0].x = 0.5f;                                              // two seconds long
        g.Link(colour, 0, times, 0);
        g.Link(wave, 0, times, 1);
        g.Link(times, 0, g.Output()->id, GraphNodes::Glow);
        const auto graph = std::make_shared<MaterialGraphAsset>(g);
        auto glows = MaterialFactory::CreateLitMaterial("glows"), other = MaterialFactory::CreateLitMaterial("other");
        for (const auto& m : { glows, other }) { m->SetDiffuseColor({ 0, 0, 0, 1 }); m->SetRoughness(1.0f); m->SetGraph(graph); }
        look(glows);
        const auto green = [&](float when) { time = when; const Picture p = draw(); return static_cast<int>(at(p, -2.5f, 0.0f)[1]); };
        const int a = green(10.0f), b = green(10.5f), c = green(11.0f), again = green(12.0f);
        std::printf("the glow over a second: %d %d %d, a wave later %d\n", a, b, c, again);
        CHECK(std::abs(c - a) > 60 && b > (std::min)(a, c) && b < (std::max)(a, c) && std::abs(again - a) <= 1);

        const uint32_t before = made();
        time = c > a ? 11.0f : 10.0f;
        const Picture bright = draw();
        Look("glow", bright);
        glows->SetGraphValue(colour, { 0.8f, 0.0f, 0.0f, 1.0f });
        const Picture red = draw();
        CHECK(at(red, -2.5f, 0.0f)[0] > 100 && at(red, -2.5f, 0.0f)[1] < 40);
        look(other);
        CHECK(Nearly(bright, draw()));                                          // the graph's value is still the other's
        g.Find(colour)->values[0] = { 0.0f, 0.0f, 0.8f, 1.0f };
        graph->Set(g);
        const Picture blue = draw();
        CHECK(at(blue, -2.5f, 0.0f)[2] > 100 && at(blue, -2.5f, 0.0f)[1] < 40);         // changed in the graph: at once
        look(glows);
        CHECK(Nearly(red, draw()) && made() == before);                         // ... but not where a material has its own; and no shader was made

        // the graph is wrong for a moment: what was there stays
        MaterialGraph wrong = g;
        uint32_t last = 0;
        for (int i = 0; i < 5; ++i) last = wrong.Add("Picture", 0, 0);
        wrong.Link(last, 0, wrong.Output()->id, GraphNodes::BaseColour);
        graph->Set(wrong);
        CHECK(!graph->Code().problems.empty() && Nearly(red, draw()));
        graph->Set(g);
        CHECK(Nearly(red, draw()));
    }

    // ---- the holes of a dissolve, and those of its shadow 4.4 m to the right
    if (dissolve)
    {
        const DissolveGraph d = Dissolves();
        const auto graph = std::make_shared<MaterialGraphAsset>(d.graph);
        auto eaten = MaterialFactory::CreateCutoutMaterial("eaten");
        eaten->SetDiffuseColor({ 0, 0, 0, 1 });
        eaten->SetEmissiveColor({ 0, 0.8f, 0, 1 });
        eaten->SetRoughness(1.0f);
        eaten->SetCullMode(RHI::CullMode::None);
        eaten->SetGraph(graph);
        thing.Get<MeshRendererComponent>().mesh = sheet;
        look(eaten);
        int solidBefore = 1 << 30;
        for (const float amount : { 0.0f, 0.35f, 0.6f, 1.0f })
        {
            eaten->SetGraphValue(d.amount, { amount, 0, 0, 0 });
            draw();
            const Picture picture = draw();
            Look("dissolved", picture);
            const auto solid = [&](float x, float z) { const uint8_t* p = at(picture, x, z, 2.0f); return p[1] > 60 && p[0] < p[1] / 2; };
            const auto lit = [&](float x, float z) { return at(picture, x, z)[0]; };
            const int light = lit(5.3f, 4.0f);
            int places = 0, points = 0, solids = 0, wrong = 0;            // (clear of the edge of the sheet, where its shadow is soft)
            for (float x = -4.2f; x < -0.85f; x += 0.05f)
                for (float z = -1.7f; z < 1.7f; z += 0.05f)
                {
                    // where it is the same all around: a shadow has a soft edge
                    const bool here = solid(x, z);
                    bool clear = true;
                    for (float dx = -0.15f; dx < 0.2f; dx += 0.075f) for (float dz = -0.15f; dz < 0.2f; dz += 0.075f) clear &= solid(x + dx, z + dz) == here;
                    ++places;
                    solids += here;
                    if (!clear) continue;
                    ++points;
                    wrong += (lit(x + 4.4f, z) < light * 0.6f) != here;
                }
            std::printf("dissolved %.2f: %d of %d places solid; the shadow is another at %d of %d\n", amount, solids, places, wrong, points);
            CHECK(points > 500 && wrong <= points / 100);
            CHECK(solids < solidBefore && (amount > 0.0f || solids == places) && (amount < 1.0f || solids == 0));
            solidBefore = solids;
        }
        // moving, with a history: MotionPass has programs of its own
        eaten->SetGraphValue(d.amount, { 0.4f, 0, 0, 0 });
        view->SetAntiAliasing(AntiAliasing::Temporal);
        for (int i = 0; i < 6; ++i) { thing.Get<TransformComponent>().position.z = 0.1f * i; time += 0.016f; draw(); }
        view->SetAntiAliasing(AntiAliasing::Off);
        thing.Get<TransformComponent>().position.z = 0.0f;
        draw();

        // ---- made aside: the material without its graph first, then the same picture as when it is waited for
        const Picture waited = draw();
        ShaderCacheConfig config = shaders->GetConfig();
        config.compileGraphsAside = true;
        shaders->SetConfig(config);
        const auto twin = std::make_shared<MaterialGraphAsset>(d.graph);
        eaten->SetGraph(twin);
        eaten->SetGraphValue(d.amount, { 0.4f, 0, 0, 0 });
        const Picture first = draw();
        const auto begun = std::chrono::steady_clock::now();
        int frames = 0;
        Picture then = draw();
        while (shaders->IsMakingGraph(twin->Id()) && std::chrono::steady_clock::now() - begun < std::chrono::seconds(30)) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); then = draw(); ++frames; }
        then = draw();
        std::printf("made aside: %d pixels differ at first, %d after %d frames\n", Different(waited, first), Different(waited, then), frames);
        CHECK(Nearly(waited, then));
    }
    for (const ShaderCompileError& error : shaders->GetErrors()) std::printf("FAIL %s: %s\n", error.file.c_str(), error.message.c_str());
    CHECK(shaders->ErrorCount() == 0);

    view.reset();
    renderer.Shutdown();
    DestroyWindow(window);
    if (fails) { std::printf("%d check(s) failed\n", fails); return 1; }
    std::printf("material graph render tests passed\n");
    return 0;
}
