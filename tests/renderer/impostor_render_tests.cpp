// Things far away drawn as pictures of themselves (renderer/Impostors) against the same things drawn as meshes: from all sides, among others,
// half way between the two, and after their material changed.
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
//     impostor_render_tests --look <folder>     the pictures it compares
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "RHI/GraphicsDevice.h"
#include "renderer/ShaderCache.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/scatter/ScatterGenerator.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <chrono>
#include <thread>
#include <vector>
#include <windows.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <wrl/client.h>

using namespace DXEngine;
using namespace DirectX;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    constexpr int kSize = 256;
    std::filesystem::path g_Look;

    struct Picture
    {
        std::vector<uint8_t> p;
        const uint8_t* At(int x, int y) const { return &p[(static_cast<size_t>(y) * kSize + x) * 4]; }
        void Save(const std::string& name) const
        {
            if (g_Look.empty()) return;
            std::ofstream out(g_Look / (name + ".ppm"), std::ios::binary);
            out << "P6\n" << kSize << " " << kSize << "\n255\n";
            for (size_t i = 0; i < p.size(); i += 4) out.write(reinterpret_cast<const char*>(&p[i]), 3);
        }
    };

    // A picture whose alpha is 'alpha(x, y)', 0 or 255
    std::shared_ptr<RHI::ITexture> Holes(Renderer& renderer)
    {
        constexpr int n = 64;
        std::vector<uint8_t> texels(n * n * 4);
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x)
            {
                uint8_t* t = &texels[(y * n + x) * 4];
                t[0] = 90; t[1] = static_cast<uint8_t>(110 + 2 * x); t[2] = 50;
                const float dx = (x % 16) - 7.5f, dy = (y % 16) - 7.5f;
                t[3] = dx * dx + dy * dy < 40.0f ? 255 : 0;
            }
        RHI::TextureDesc desc;
        desc.width = desc.height = n;
        desc.format = RHI::TextureFormat::RGBA8_SRGB;
        desc.initialData = texels.data();
        desc.debugName = "holes";
        return renderer.GetDevice()->CreateTexture(desc);
    }

    // A thing that is easily told from the wrong side: a post, a red ball on one side of it, and a leaf with holes across the top, each a part of
    // its own that stands where its matrix says.
    std::shared_ptr<const FoliageModel> Signpost(Renderer& renderer)
    {
        const auto device = renderer.GetDevice();
        auto model = std::make_shared<FoliageModel>();
        const auto part = [&](std::shared_ptr<Mesh> mesh, std::shared_ptr<Material> material, const XMMATRIX& where)
        {
            FoliagePart p;
            p.mesh = std::move(mesh);
            p.material = std::move(material);
            XMStoreFloat4x4(&p.local, where);
            p.moved = true;
            model->parts.push_back(std::move(p));
        };
        auto wood = MaterialFactory::CreateLitMaterial("wood");
        wood->SetDiffuseColor({ 0.45f, 0.30f, 0.18f, 1 });
        wood->SetRoughness(0.9f);
        auto red = MaterialFactory::CreateLitMaterial("red");
        red->SetDiffuseColor({ 0.8f, 0.05f, 0.04f, 1 });
        red->SetRoughness(0.4f);
        auto leaf = MaterialFactory::CreateCutoutMaterial("leaf");
        leaf->SetTexture(TextureSlot::Diffuse, Holes(renderer));
        leaf->SetCullMode(RHI::CullMode::None);
        leaf->SetRoughness(0.8f);
        part(Mesh::CreateCube(device, 1.0f), wood, XMMatrixScaling(0.5f, 4.0f, 0.5f) * XMMatrixTranslation(0, 2, 0));
        part(Mesh::CreateSphere(device, 0.7f, 24), red, XMMatrixTranslation(1.1f, 2.6f, 0));
        part(Mesh::CreateQuad(device, 3.0f, 2.0f), leaf, XMMatrixRotationY(0.6f) * XMMatrixTranslation(0, 4.2f, 0.4f));
        IndexMaterials(*model);
        model->radius = 5.6f;
        model->height = 5.2f;
        return model;
    }

    struct Stage
    {
        Renderer& renderer;
        Scene scene;
        std::shared_ptr<Camera> camera = std::make_shared<Camera>();
        std::unique_ptr<RenderView> view;
        Entity ground, scatter;
        XMFLOAT4X4 thing{};                              // the first one's matrix

        Stage(Renderer& r, std::shared_ptr<const FoliageModel> model, const char* shape, float groundSize, float spacing) : renderer(r)
        {
            view = r.CreateView("impostors");
            view->SetSize(kSize, kSize);
            view->SetAntiAliasing(AntiAliasing::Off);
            view->SetClearColor(0.0f, 0.0f, 1.0f);
            RenderEnvironment e;
            e.toneMapper = ToneMapper::Linear;
            e.bloom.enabled = false;
            e.shadows.enabled = false;
            e.ambientOcclusion.enabled = false;
            renderer.SetEnvironment(e);
            SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.55f, -0.6f, -0.5f }, { 1.0f, 0.95f, 0.86f }, 2.0f);
            auto dark = MaterialFactory::CreateUnlitMaterial("ground");
            dark->SetDiffuseColor({ 0, 0, 1, 1 });                           // the background's colour: only the things are seen
            ground = scene.CreateEntity("ground");
            auto& mesh = ground.Add<MeshRendererComponent>();
            mesh.mesh = Mesh::CreatePlane(renderer.GetDevice(), groundSize, groundSize);
            mesh.materials = { dark };
            ScatterItem item;
            item.spacing = std::max(spacing, 1.0f);
            item.viewDistance = 5000.0f;
            item.variants[0].shape = shape;
            item.variants[0].loaded = std::move(model);
            scatter = scene.CreateEntity("Scatter");
            ScatterComponent made;
            made.surfaces = { scene.GetUuid(ground) };
            made.AddItem(item);
            if (spacing <= 0.0f)                             // one alone, turned and larger than its model
            {
                made.items[0].density = 0.0f;
                ScatterEdit one;
                one.number = made.nextEdit++;
                one.item = made.items[0].id;
                one.added = true;
                one.on = scene.GetUuid(ground);
                XMStoreFloat4(&one.turn, XMQuaternionRotationRollPitchYaw(0.08f, 0.9f, -0.05f));
                one.scale = { 1.2f, 1.2f, 1.2f };
                made.edits.push_back(one);
            }
            scatter.Add<ScatterComponent>(std::move(made));
            TransformSystem::Update(scene);
            std::shared_ptr<const FoliageModels> shapes;
            ScatterSystem::Finish(scene, shapes, renderer.GetDevice());
            CHECK(scatter.Runtime<ScatterComponent>().Count() > 0);
            for (const auto& draw : scatter.Runtime<ScatterComponent>().draws)
                for (const auto* tiles : draw.patch->All())
                    for (const auto& tile : *tiles)
                        if (tile && !tile->matrices.empty() && !tile->matrices[0].empty())
                            XMStoreFloat4x4(&thing, XMLoadFloat4x4(&tile->matrices[0][0]) * XMLoadFloat4x4(&draw.world));
        }
        ScatterComponent& Things() { return scatter.Get<ScatterComponent>(); }
        ScatterItem& Item() { return Things().items[0]; }
        // Looks at the first thing's middle from 'distance', 'turn' round it and 'up' over the level (radians), so that 'metres' fill the picture
        void LookFrom(float turn, float up, float distance, float middle, float metres)
        {
            const XMFLOAT3 at{ thing._41, thing._42 + middle, thing._43 };
            const float level = std::cos(up) * distance;
            camera->SetProjectionParams(2.0f * std::atan(0.5f * metres / distance), 1.0f, distance * 0.1f, distance * 10.0f);
            camera->SetPosition({ at.x + std::sin(turn) * level, at.y + std::sin(up) * distance, at.z + std::cos(turn) * level });
            camera->SetRotation({ -up, turn, 0 });       // (0 looks towards -z)
        }
        void Show()
        {
            TransformSystem::Update(scene);
            camera->GetViewMatrix4X4();
            camera->GetProjection4X4();
            renderer.Render(*view, &scene, camera);
        }
        Picture Draw()
        {
            Show();
            Picture p;
            renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, p.p);
            renderer.Present();
            p.p.resize(static_cast<size_t>(kSize) * kSize * 4);
            return p;
        }
        uint32_t DrawnAsPictures() { return view->GetStats().impostorsDrawn; }
        // Draws until the pictures are there; false when they never are
        bool TakePictures()
        {
            for (int i = 0; i < 60; ++i)
            {
                Show();
                renderer.Present();
                if (DrawnAsPictures() > 0) return true;
            }
            return false;
        }
    };

    struct Difference { double outline = 0, colour = 0; size_t covered = 0; };        // the share of its pixels that only one has; the mean difference of the others, 0..255
    bool Background(const uint8_t* c) { return c[2] > 200 && c[0] < 40 && c[1] < 40; }
    Difference Compare(const Picture& mesh, const Picture& picture)
    {
        size_t either = 0, both = 0;
        double sum[2][3]{};
        for (int y = 0; y < kSize; ++y)
            for (int x = 0; x < kSize; ++x)
            {
                const uint8_t *a = mesh.At(x, y), *b = picture.At(x, y);
                const bool inA = !Background(a), inB = !Background(b);
                if (inA || inB) ++either;
                if (!inA || !inB) continue;
                ++both;
                for (int c = 0; c < 3; ++c) { sum[0][c] += a[c]; sum[1][c] += b[c]; }
            }
        Difference d;
        d.covered = either;
        d.outline = either ? 1.0 - static_cast<double>(both) / either : 1.0;
        for (int c = 0; c < 3; ++c) d.colour = std::max(d.colour, both ? std::fabs(sum[0][c] - sum[1][c]) / both : 255.0);
        return d;
    }

    // ---- the picture of a thing against its mesh, from all sides
    void TestFromAllSides(Renderer& renderer, const char* name, std::shared_ptr<const FoliageModel> model, const char* shape, float middle, float metres,
                          double outline, double colour)
    {
        Stage s(renderer, std::move(model), shape, 8.0f, 0.0f);
        s.Item().impostorFrom = 20.0f;
        s.LookFrom(0.3f, 0.1f, 60.0f, middle, metres);
        CHECK(s.TakePictures());
        double worst = 0, off = 0, mean = 0;
        int n = 0;
        for (const float up : { 0.0f, 0.25f, 0.6f, 1.1f, 1.5f })
            for (int i = 0; i < 7; ++i)
            {
                s.LookFrom(0.37f + i * XM_2PI / 7.0f, up, 60.0f, middle, metres);
                s.Item().impostor = true;
                const Picture picture = s.Draw();
                CHECK(s.DrawnAsPictures() == 1);
                s.Item().impostor = false;
                const Picture mesh = s.Draw();
                CHECK(s.DrawnAsPictures() == 0);
                const Difference d = Compare(mesh, picture);
                CHECK(d.covered > 500);
                worst = std::max(worst, d.outline);
                off = std::max(off, d.colour);
                mean += d.outline;
                ++n;
                if (i < 3)
                {
                    const std::string file = std::string(name) + "_" + std::to_string(static_cast<int>(up * 100)) + "_" + std::to_string(i);
                    mesh.Save(file + "_a");
                    picture.Save(file + "_b");
                }
            }
        std::printf("  %s: %.1f %% of its pixels are another one's (at worst %.1f %%), the colour is off by %.1f of 255 at worst\n", name, 100 * mean / n, 100 * worst, off);
        CHECK(worst < outline);
        CHECK(off < colour);
    }

    // ---- its shaders are made while it is drawn already: the mesh until they are there, never a hole, and then a whole picture
    void TestShadersMadeAside(Renderer& renderer)
    {
        Stage s(renderer, Signpost(renderer), "pine", 8.0f, 0.0f);
        s.Item().impostorFrom = 20.0f;
        s.LookFrom(0.9f, 0.1f, 60.0f, 2.6f, 9.0f);
        ShaderCacheConfig config = renderer.GetShaderCache()->GetConfig();
        config.compileAside = true;
        renderer.GetShaderCache()->SetConfig(config);
        std::vector<size_t> covered;                       // pixels of it in each frame
        int frames = 0, after = 0, idle = 0;
        // (Given up when nothing is being made any more and it still is no picture, not after so many frames: how long the shaders take is up to
        // what else the computer does.)
        for (; idle < 600 && after < 5; ++frames)
        {
            const Picture p = s.Draw();
            size_t seen = 0;
            for (int y = 0; y < kSize; ++y) for (int x = 0; x < kSize; ++x) seen += !Background(p.At(x, y));
            covered.push_back(seen == static_cast<size_t>(kSize) * kSize ? 0 : seen);       // (all of it: black, the finished picture has no shader yet)
            after += s.DrawnAsPictures() > 0;
            idle = renderer.GetShaderCache()->Making() > 0 ? 0 : idle + 1;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(s.DrawnAsPictures() == 1 && frames > 10);
        const size_t whole = covered.back();
        const auto there = std::find_if(covered.begin(), covered.end(), [&](size_t n) { return n > whole / 2; });
        CHECK(whole > 500 && std::all_of(there, covered.end(), [&](size_t n) { return n > whole / 2; }));
        config.compileAside = false;
        renderer.GetShaderCache()->SetConfig(config);
        const Picture picture = s.Draw();
        s.Item().impostor = false;
        const Difference d = Compare(s.Draw(), picture);
        std::printf("  made aside: after %d frames; %.1f %% of its pixels are another one's, the colour is off by %.1f\n", frames, 100 * d.outline, d.colour);
        CHECK(d.outline < 0.35 && d.colour < 12.0);
    }

    // ---- half way from mesh to picture each has some of the pixels, and together they have all of them
    void TestBetween(Renderer& renderer)
    {
        Stage s(renderer, nullptr, "pine", 8.0f, 0.0f);
        s.Item().impostorFrom = 20.0f;
        s.LookFrom(0.9f, 0.1f, 60.0f, 3.0f, 10.0f);
        CHECK(s.TakePictures());
        s.Item().impostor = false;
        const Picture mesh = s.Draw();
        s.Item().impostor = true;
        for (const float share : { 0.2f, 0.5f, 0.8f })
        {
            const XMFLOAT3 eye = s.camera->GetPositionFloat3();
            const float distance = std::sqrt((eye.x - s.thing._41) * (eye.x - s.thing._41) + (eye.y - s.thing._42) * (eye.y - s.thing._42) + (eye.z - s.thing._43) * (eye.z - s.thing._43));
            s.Item().impostorFrom = distance / (0.9f + 0.1f * share);
            const Picture both = s.Draw();
            both.Save("between_" + std::to_string(static_cast<int>(share * 100)));
            CHECK(s.DrawnAsPictures() == 1);
            const Difference d = Compare(mesh, both);
            std::printf("  %.0f %% on the way: %.1f %% of its pixels are another one's, the colour is off by %.1f\n", 100 * share, 100 * d.outline, d.colour);
            CHECK(d.outline < 0.05 && d.colour < 3.0);
        }
        s.Item().impostorFrom = 80.0f;                       // not there yet: the mesh as ever, to the pixel
        CHECK(s.Draw().p == mesh.p && s.DrawnAsPictures() == 0);
    }

    // ---- another colour: new pictures, and the mesh until they are there
    void TestChanged(Renderer& renderer)
    {
        Stage s(renderer, Signpost(renderer), "pine", 8.0f, 0.0f);
        s.Item().impostorFrom = 20.0f;
        s.LookFrom(0.9f, 0.1f, 60.0f, 2.6f, 9.0f);
        CHECK(s.TakePictures());
        const std::shared_ptr<Material> red = s.Item().variants[0].loaded->parts[1].material;
        red->SetDiffuseColor({ 0.05f, 0.7f, 0.05f, 1 });
        s.Show();
        renderer.Present();
        CHECK(s.DrawnAsPictures() == 0);
        CHECK(s.TakePictures());
        const Picture picture = s.Draw();
        s.Item().impostor = false;
        const Difference d = Compare(s.Draw(), picture);
        CHECK(d.colour < 12.0);

        // what glows cannot be one, and is one again when it no longer does
        s.Item().impostor = true;
        red->SetEmissiveColor({ 1, 1, 1, 1 });
        red->SetEmissiveIntensity(2.0f);
        for (int i = 0; i < 30; ++i) { s.Show(); renderer.Present(); CHECK(s.DrawnAsPictures() == 0); }
        red->SetEmissiveIntensity(0.0f);
        CHECK(s.TakePictures());

        renderer.SetImpostors(false);
        s.Show();
        CHECK(s.DrawnAsPictures() == 0);
        renderer.SetImpostors(true);
    }

    // ---- a wood, all of it as pictures: each tree among the others, with its own turn, size and depth
    void TestWood(Renderer& renderer)
    {
        Stage s(renderer, nullptr, "pine", 60.0f, 5.0f);
        s.Item().impostorFrom = 60.0f;
        XMStoreFloat4x4(&s.thing, XMMatrixIdentity());       // (its middle)
        s.LookFrom(0.4f, 0.35f, 150.0f, 2.0f, 84.0f);
        CHECK(s.TakePictures());
        const Picture pictures = s.Draw();
        const uint32_t drawn = s.DrawnAsPictures(), triangles = s.view->GetStats().trianglesRendered;
        s.Item().impostor = false;
        const Picture meshes = s.Draw();
        pictures.Save("wood_b");
        meshes.Save("wood_a");
        const Difference d = Compare(meshes, pictures);
        std::printf("  %zu trees, %u as pictures: %.1f %% of the pixels are another one's, the colour is off by %.1f; %u triangles, not %u\n",
                    s.scatter.Runtime<ScatterComponent>().Count(), drawn, 100 * d.outline, d.colour, triangles, s.view->GetStats().trianglesRendered);
        CHECK(drawn == s.scatter.Runtime<ScatterComponent>().Count());
        CHECK(triangles * 5 < s.view->GetStats().trianglesRendered);
        CHECK(d.outline < 0.12 && d.colour < 4.0);
    }

    // ---- with everything a scene has on: shadows, ambient occlusion, temporal anti-aliasing; what comes out is asked of the debug layer
    void TestEverythingOn(Renderer& renderer)
    {
        Stage s(renderer, nullptr, "pine", 60.0f, 5.0f);
        s.Item().impostorFrom = 140.0f;                      // (some on this side of it, some between, some beyond)
        RenderEnvironment e;
        renderer.SetEnvironment(e);
        s.view->SetAntiAliasing(AntiAliasing::Temporal);
        XMStoreFloat4x4(&s.thing, XMMatrixIdentity());
        s.LookFrom(0.4f, 0.35f, 150.0f, 2.0f, 84.0f);
        CHECK(s.TakePictures());
        for (int i = 0; i < 8; ++i) { s.LookFrom(0.4f + 0.02f * i, 0.35f, 150.0f, 2.0f, 84.0f); s.Draw(); }
        CHECK(s.DrawnAsPictures() > 0 && s.DrawnAsPictures() < s.scatter.Runtime<ScatterComponent>().Count());
    }

    // What the debug layer of D3D11 has said (a Release build has none): nothing is what it should say
    void AskTheDebugLayer(ID3D11InfoQueue& said)
    {
        const UINT64 count = said.GetNumStoredMessages();
        int shown = 0;
        for (UINT64 i = 0; i < count; ++i)
        {
            SIZE_T size = 0;
            said.GetMessage(i, nullptr, &size);
            std::vector<uint8_t> bytes(size);
            auto* message = reinterpret_cast<D3D11_MESSAGE*>(bytes.data());
            if (FAILED(said.GetMessage(i, message, &size)) || message->Severity > D3D11_MESSAGE_SEVERITY_WARNING) continue;
            ++fails;
            if (++shown <= 5) std::printf("FAIL the debug layer: %s\n", message->pDescription);
        }
        std::printf("the debug layer: %d warnings\n", shown);
    }
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc >= 3 && std::string(argv[1]) == "--look")
    {
        g_Look = std::filesystem::absolute(argv[2]);
        std::filesystem::create_directories(g_Look);
    }
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    // The shader cache's threads are of a low priority, and a build beside this leaves them nothing for minutes. One class up they have their
    // turn beside it, and are still behind the thread that draws.
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
    HWND window = CreateWindowExA(0, "STATIC", "impostor test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }

    Microsoft::WRL::ComPtr<ID3D11InfoQueue> said;
    if (SUCCEEDED(static_cast<ID3D11Device*>(renderer.GetDevice()->GetnativeDevice())->QueryInterface(IID_PPV_ARGS(&said))))
    {
        said->SetMessageCountLimit(100000);
        said->ClearStoredMessages();
    }

    TestShadersMadeAside(renderer);                       // (first: they are not there yet)
    TestFromAllSides(renderer, "signpost", Signpost(renderer), "pine", 2.6f, 9.0f, 0.35, 12.0);
    TestFromAllSides(renderer, "pine", nullptr, "pine", 3.0f, 10.0f, 0.15, 8.0);
    TestFromAllSides(renderer, "rock", nullptr, "rock", 0.5f, 4.0f, 0.10, 6.0);

    TestBetween(renderer);
    TestChanged(renderer);
    TestWood(renderer);
    TestEverythingOn(renderer);
    if (said) AskTheDebugLayer(*said.Get());

    for (const ShaderCompileError& error : renderer.GetShaderCache()->GetErrors()) std::printf("FAIL %s: %s\n", error.file.c_str(), error.message.c_str());
    CHECK(renderer.GetShaderCache()->ErrorCount() == 0);
    std::printf(fails ? "%d FAILED\n" : "impostor render tests passed\n", fails);
    return fails ? 1 : 0;
}
