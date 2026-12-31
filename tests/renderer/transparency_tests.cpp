// ============================================================================
// transparency_tests: what is see-through, drawn and read back.
//   - leaves in one mesh, the ones at the back drawn last (as a tree's are, seen from the wrong side): the front ones hide them, as a
//     cut-out and as a blended material; two such things as well, whichever is sorted first
//   - the soft edge of a leaf still lets the back show through, and so does glass, everywhere
//   - a solid thing that fades: as ever while its alpha is 1, then the background and what is behind it through its front, but not its own inside,
//     and nothing of it at 0; an additive one gives off less; with glass in the picture as well
//   - the debug layer of D3D11 has nothing to say about any of it, with ambient occlusion and without (a shader that writes a picture
//     that is not bound: "expects a Render Target View bound to slot 1")
//
// transparency_tests --look <model> <folder> [<other model>]: that model (the other one stands around it, and it is seen from above too) as it was drawn before, blended with its solid parts first, and as it is imported.
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0.
// ============================================================================
#include "assets/model/ModelLoader.h"
#include "camera/Camera.h"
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
#include "scene/foliage/FoliageModels.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/scatter/ScatterSystem.h"
#include <DirectXCollision.h>
#include <d3d11.h>
#include <d3d11sdklayers.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <windows.h>

using namespace DXEngine;
using namespace DirectX;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    constexpr int kSize = 512;

    struct Picture
    {
        std::vector<uint8_t> rgba;
        const uint8_t* At(int x, int y) const { return &rgba[(static_cast<size_t>(y) * kSize + x) * 4]; }
        int R(int x, int y) const { return At(x, y)[0]; }
        int G(int x, int y) const { return At(x, y)[1]; }
        int B(int x, int y) const { return At(x, y)[2]; }
        void Save(const std::filesystem::path& file) const
        {
            std::ofstream out(file, std::ios::binary);
            out << "P6\n" << kSize << " " << kSize << "\n255\n";
            for (size_t i = 0; i < rgba.size(); i += 4) out.write(reinterpret_cast<const char*>(&rgba[i]), 3);
        }
    };

    // Two leaves side by side in one picture, red and green: solid discs in nothing, a few pixels soft around.
    std::shared_ptr<RHI::ITexture> Leaves(RHI::IGraphicsDevice& device)
    {
        constexpr int w = 256, h = 128;
        std::vector<uint8_t> px;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                const float dx = (x % 128) - 63.5f, dy = y - 63.5f;
                const float a = std::min(1.0f, std::max(0.0f, (50.0f - std::sqrt(dx * dx + dy * dy)) / 4.0f));
                px.push_back(x < 128 ? 255 : 0);
                px.push_back(x < 128 ? 0 : 255);
                px.push_back(0);
                px.push_back(static_cast<uint8_t>(a * 255.0f + 0.5f));
            }
        PreparedImage image = ImageLoader::PrepareFromRGBA8(std::move(px), w, h, "leaves", TextureColorSpace::SRGB);
        return ImageLoader::CreatePrepared(device, image);
    }

    // Cards facing the camera (it looks down -z), in this order in the index buffer.
    struct Card { float x, z; bool green; };
    std::shared_ptr<Mesh> Cards(const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::vector<Card>& cards)
    {
        using A = RHI::VertexAttributeType;
        auto vertices = std::make_unique<VertexData>(VertexLayout::CreateLit());
        vertices->Resize(cards.size() * 4);
        auto indices = std::make_unique<IndexData>(IndexType::UInt16);
        for (size_t c = 0; c < cards.size(); ++c)
        {
            const float u = cards[c].green ? 0.5f : 0.0f;
            const uint32_t v = static_cast<uint32_t>(c * 4);
            const float corner[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
            for (uint32_t i = 0; i < 4; ++i)
            {
                vertices->SetAttribute(v + i, A::Position, XMFLOAT3(cards[c].x + corner[i][0], corner[i][1], cards[c].z));
                vertices->SetAttribute(v + i, A::Normal, XMFLOAT3(0, 0, 1));
                vertices->SetAttribute(v + i, A::TexCoord0, XMFLOAT2(u + (corner[i][0] + 1) * 0.25f, (1 - corner[i][1]) * 0.5f));
            }
            indices->AddTriangle(v, v + 1, v + 2);
            indices->AddTriangle(v + 2, v + 3, v);
        }
        auto resource = std::make_unique<MeshResource>("Cards");
        resource->SetVertexData(std::move(vertices));
        resource->SetIndexData(std::move(indices));
        resource->SetTopology(RHI::PrimitiveTopology::TriangleList);
        resource->GenerateTangents();
        return std::make_shared<Mesh>(std::move(resource), device);
    }

    struct Stage
    {
        Renderer& renderer;
        Scene scene;
        std::shared_ptr<Camera> camera = std::make_shared<Camera>();
        std::unique_ptr<RenderView> view;
        explicit Stage(Renderer& r) : renderer(r)
        {
            view = r.CreateView("transparency");
            view->SetSize(kSize, kSize);
            view->SetAntiAliasing(AntiAliasing::Off);
            view->SetClearColor(0.0f, 0.0f, 1.0f);
            camera->SetProjectionParams(0.8f, 1.0f, 0.1f, 200.0f);
            camera->SetPosition({ 0, 0, 6 });
            camera->SetRotation({ 0, 0, 0 });
            Occlusion(true);
        }
        void Occlusion(bool on)
        {
            RenderEnvironment e;
            e.ambientColor = { 1, 1, 1 };
            e.ambientIntensity = 0.8f;
            e.toneMapper = ToneMapper::Linear;
            e.bloom.enabled = false;
            e.ambientOcclusion.enabled = on;
            renderer.SetEnvironment(e);
        }
        Entity Add(const std::shared_ptr<Mesh>& mesh, const std::shared_ptr<Material>& look, XMFLOAT3 at = { 0, 0, 0 })
        {
            Entity e = SceneFactory::CreateCube(scene, renderer.GetDevice(), "Thing", 1.0f, look);
            e.Get<MeshRendererComponent>().mesh = mesh;
            e.Get<TransformComponent>().position = at;
            return e;
        }
        Picture Draw()
        {
            TransformSystem::Update(scene);
            camera->GetViewMatrix4X4();
            camera->GetProjection4X4();
            renderer.Render(*view, &scene, camera);
            Picture p;
            renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, p.rgba);
            renderer.Present();
            p.rgba.resize(static_cast<size_t>(kSize) * kSize * 4);
            return p;
        }
    };

    std::shared_ptr<Material> Look(const char* name, const RenderState& state, std::shared_ptr<RHI::ITexture> picture)
    {
        auto m = MaterialFactory::CreateLitMaterial(name);
        m->SetDiffuseColor({ 1, 1, 1, 1 });
        m->SetRoughness(1.0f);
        m->SetTexture(TextureSlot::Diffuse, std::move(picture));
        m->SetRenderState(state);
        m->SetCullMode(RHI::CullMode::None);
        return m;
    }

    int LookAt(Renderer& renderer, const std::string& model, const std::filesystem::path& folder, const std::string& around)
    {
        std::filesystem::create_directories(folder);
        ModelLoader loader(renderer.GetDevice());
        const auto asset = loader.LoadModel(model);
        const auto other = around.empty() ? nullptr : loader.LoadModel(around);
        if (!asset || (!around.empty() && !other)) { std::printf("%s could not be loaded\n", (asset ? around : model).c_str()); return 1; }
        for (const char* how : { "before", "blended", "imported" })
        {
            Stage s(renderer);
            s.view->SetClearColor(0.5f, 0.7f, 1.0f);
            SceneFactory::CreateDirectionalLight(s.scene, "Sun", { -0.4f, -1.0f, -0.5f }, { 1, 1, 1 }, 3.0f);
            Entity root = SceneFactory::Instantiate(s.scene, asset, "Model");
            TransformSystem::Update(s.scene);
            DirectX::BoundingBox all; bool any = false;
            for (auto [e, t, r] : s.scene.Registry().view<TransformComponent, MeshRendererComponent>().each())
            {
                const auto local = r.mesh->GetBoundingBox();
                DirectX::BoundingBox box;
                DirectX::BoundingBox::CreateFromPoints(box, XMLoadFloat3(&local.min), XMLoadFloat3(&local.max));
                box.Transform(box, XMLoadFloat4x4(&t.world));
                if (any) DirectX::BoundingBox::CreateMerged(all, all, box); else all = box;
                any = true;
                r.materials.resize(r.mesh->GetDrawnSubmeshCount());
                for (size_t i = 0; i < r.materials.size(); ++i)
                {
                    const auto own = r.materials[i] ? r.materials[i] : r.mesh->GetMaterial(i);
                    if (!own) continue;
                    if (std::string(how) == "imported")
                    {
                        std::printf("  %s: %s\n", own->GetName().c_str(), own->IsAlphaTest() ? "cut-out" : own->IsBlended() ? "blended" : "solid");
                        continue;
                    }
                    if (!own->IsAlphaTest()) continue;
                    auto copy = MaterialFactory::CreateOverride(own);
                    RenderState state = RenderState::Blended();
                    if (std::string(how) == "before") state.depthWrite = DepthWriteMode::Off;     // (and so no solid part)
                    copy->SetRenderState(state);
                    r.materials[i] = copy;
                }
            }
            const float radius = std::sqrt(all.Extents.x * all.Extents.x + all.Extents.y * all.Extents.y + all.Extents.z * all.Extents.z);
            s.camera->SetProjectionParams(0.8f, 1.0f, radius * 0.01f, radius * 20.0f);
            s.camera->SetPosition({ all.Center.x, all.Center.y, all.Center.z + radius * 1.9f });
            s.Draw();
            s.Draw().Save(folder / (std::string(how) + ".ppm"));
            s.camera->SetPosition({ all.Center.x, all.Center.y, all.Center.z + radius * 14.0f });
            s.Draw().Save(folder / (std::string(how) + "_far.ppm"));
            if (!other) continue;
            // a Scatter of the others, half as tall as it, on a ground that takes the shadows
            auto ground = MaterialFactory::CreateLitMaterial("ground");
            ground->SetDiffuseColor({ 0.3f, 0.28f, 0.13f, 1.0f });
            Entity floor = s.Add(Mesh::CreatePlane(renderer.GetDevice(), radius * 6, radius * 6), ground, { all.Center.x, all.Center.y - all.Extents.y, all.Center.z });
            ScatterItem item;
            item.spacing = radius * 0.55f;
            item.viewDistance = radius * 20.0f;
            ScatterVariant& v = item.variants[0];
            v.model = around;
            v.loaded = FoliageModelFrom(*other, "pine");
            if (!v.loaded) { std::printf("%s cannot be scattered\n", around.c_str()); return 1; }
            item.minScale = item.maxScale = all.Extents.y / v.loaded->height;
            for (const auto& own : v.loaded->materials)
            {
                std::shared_ptr<Material> copy;                        // none: the model's own
                if (std::string(how) != "imported" && own->IsAlphaTest())
                {
                    copy = MaterialFactory::CreateOverride(own);
                    RenderState state = RenderState::Blended();
                    if (std::string(how) == "before") state.depthWrite = DepthWriteMode::Off;
                    copy->SetRenderState(state);
                }
                v.materials.push_back(copy);
            }
            ScatterComponent made;
            made.surfaces = { s.scene.GetUuid(floor) };
            made.AddItem(item);
            Entity scatter = s.scene.CreateEntity("Scatter");
            scatter.Add<ScatterComponent>(std::move(made));
            TransformSystem::Update(s.scene);
            std::shared_ptr<const FoliageModels> shapes;
            ScatterSystem::Finish(s.scene, shapes, renderer.GetDevice());
            std::printf("  %s: %zu scattered at %.2f\n", how, scatter.Runtime<ScatterComponent>().Count(), item.minScale);
            s.camera->SetPosition({ all.Center.x, all.Center.y + radius * 1.3f, all.Center.z + radius * 1.6f });
            s.camera->SetRotation({ -0.70f, 0.0f, 0.0f });
            s.Draw();
            s.Draw().Save(folder / (std::string(how) + "_among.ppm"));
        }
        return 0;
    }
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::filesystem::path folder = argc >= 4 ? std::filesystem::absolute(argv[3]) : std::filesystem::path();
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "transparency test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    const auto device = renderer.GetDevice();
    if (argc >= 4 && std::string(argv[1]) == "--look") return LookAt(renderer, argv[2], folder, argc >= 5 ? argv[4] : "");

    // what the debug layer says from here on (a Release build has none)
    Microsoft::WRL::ComPtr<ID3D11InfoQueue> said;
    if (SUCCEEDED(static_cast<ID3D11Device*>(device->GetnativeDevice())->QueryInterface(IID_PPV_ARGS(&said))))
    {
        said->SetMessageCountLimit(100000);
        said->ClearStoredMessages();
    }
    else std::printf("no debug layer: its messages are not checked\n");

    const auto picture = Leaves(*device);
    CHECK(picture && picture->GetAlpha() == RHI::TextureAlpha::Cutout);
    const auto cutout = Look("cut-out", RenderState::Cutout(), picture);
    const auto blended = Look("blended", RenderState::Blended(), picture);
    CHECK(blended->HasSolidPart() && !cutout->HasSolidPart());
    // a red leaf in front of a green one, the green one last in the mesh; both reach from x = -1 to 1, and the green one further to the left of the picture (+x)
    const auto wrongOrder = Cards(device, { { 0.0f, 1.0f, false }, { 0.6f, -1.0f, true } });
    const auto rightOrder = Cards(device, { { 0.6f, -1.0f, true }, { 0.0f, 1.0f, false } });
    constexpr int mid = kSize / 2;

    const auto redHides = [&](const Picture& p) { return p.R(mid, mid) > 150 && p.G(mid, mid) < 40 && p.B(mid, mid) < 40; };
    for (const auto& look : { cutout, blended })
        for (const auto& mesh : { wrongOrder, rightOrder })
        {
            Stage s(renderer);
            s.Add(mesh, look);
            const Picture p = s.Draw();
            CHECK(redHides(p));
            CHECK(p.G(152, mid) > 150 && p.R(152, mid) < 40);                 // the green one where nothing is before it
            CHECK(p.B(4, 4) > 200 && p.R(4, 4) < 20);                          // nothing where there is no leaf
        }

    // both orders are the same picture, but for the soft edge (blended in the order of the mesh)
    {
        Stage a(renderer), b(renderer);
        a.Add(wrongOrder, blended);
        b.Add(rightOrder, blended);
        const Picture p = a.Draw(), q = b.Draw();
        int different = 0, soft = 0;
        for (int y = 0; y < kSize; ++y)
            for (int x = 0; x < kSize; ++x)
            {
                different += std::abs(p.R(x, y) - q.R(x, y)) + std::abs(p.G(x, y) - q.G(x, y)) > 40;
                soft += p.R(x, y) > 40 && p.B(x, y) > 40;                       // red and the blue behind it: the edge is still soft
            }
        std::printf("two orders of one mesh: %d of %d pixels differ, %d soft ones\n", different, kSize * kSize, soft);
        CHECK(different < 1500 && soft > 400);
    }

    // two things, the front one sorted FIRST (its middle is further away): the solid parts settle it
    {
        Stage s(renderer);
        s.Add(Cards(device, { { 0.0f, 1.0f, false }, { 0.0f, -40.0f, false } }), blended);      // red, and one far behind
        s.Add(Cards(device, { { 0.6f, -1.0f, true } }), blended);
        CHECK(redHides(s.Draw()));
    }

    // the back of a leaf, evenly lit from all around: as light as its front (it was black: its normal pointed away)
    {
        Stage s(renderer);
        Entity leaf = s.Add(Cards(device, { { 0.0f, 0.0f, false } }), cutout);
        const Picture front = s.Draw();
        leaf.Get<TransformComponent>().rotation = { 0.0f, 1.0f, 0.0f, 0.0f };             // half a turn
        const Picture back = s.Draw();
        std::printf("a leaf's front %d, its back %d\n", front.R(mid, mid), back.R(mid, mid));
        CHECK(front.R(mid, mid) > 150 && std::abs(front.R(mid, mid) - back.R(mid, mid)) < 5 && std::abs(front.G(mid, mid) - back.G(mid, mid)) < 5);
        leaf.Get<TransformComponent>().rotation = { 0.0f, 0.0f, 0.0f, 1.0f };
        leaf.Get<TransformComponent>().scale = { -1.0f, 1.0f, 1.0f };             // mirrored: its front is wound the other way round
        CHECK(std::abs(s.Draw().R(mid, mid) - front.R(mid, mid)) < 5);
    }

    // glass: see-through everywhere, in front of a leaf and of the background
    {
        Stage s(renderer);
        auto glass = Look("glass", RenderState::Blended(), nullptr);
        glass->SetDiffuseColor({ 1, 1, 1, 1 });
        glass->SetAlpha(0.4f);
        CHECK(!glass->HasSolidPart());
        s.Add(Mesh::CreateQuad(device, 3.0f, 3.0f), glass, { 0, 0, 2 });
        s.Add(wrongOrder, blended);
        const Picture p = s.Draw();
        CHECK(p.R(mid, mid) > p.G(mid, mid) + 30 && p.G(mid, mid) > 30);        // the red leaf, whitened
        CHECK(p.B(mid, mid - 180) > p.R(mid, mid - 180) + 10 && p.R(mid, mid - 180) > 30);
        Picture none;
        for (const bool on : { false, true }) { s.Occlusion(on); none = s.Draw(); }
        CHECK(std::abs(none.R(mid, mid) - p.R(mid, mid)) < 3);
    }

    // a solid thing that fades away (RenderState::fades)
    {
        RenderState fades = RenderState::Opaque();
        fades.fades = true;
        const auto count = [](const Picture& p, const Picture& q)
        {
            int different = 0;
            for (size_t i = 0; i < p.rgba.size(); ++i) different += std::abs(p.rgba[i] - q.rgba[i]) > 1;
            return different;
        };
        for (const bool withGlass : { false, true })
            for (const auto& mesh : { wrongOrder, rightOrder })
            {
                const auto look = Look("fades", fades, picture), plain = Look("solid", RenderState::Opaque(), picture);
                Stage s(renderer), usual(renderer), empty(renderer);
                Entity thing = s.Add(mesh, look);
                usual.Add(mesh, plain);
                for (Stage* stage : { &s, &usual, &empty })
                {
                    if (!withGlass) continue;
                    auto glass = MaterialFactory::CreateGlassMaterial();
                    stage->Add(Mesh::CreateQuad(device, 0.5f, 0.5f), glass, { -1.6f, 1.6f, 2.0f });
                }
                const Picture none = empty.Draw(), solid = s.Draw();
                CHECK(count(solid, usual.Draw()) == 0);                        // an alpha of 1: exactly as without
                int last = solid.R(mid, mid);
                const int own = solid.G(mid, mid);                             // (the shine on the red one)
                for (const float alpha : { 0.75f, 0.5f, 0.25f })
                {
                    look->SetAlpha(alpha);
                    const Picture p = s.Draw();
                    CHECK(p.R(mid, mid) < last && p.R(mid, mid) > 30 && p.G(mid, mid) <= own);       // red over blue: not the green one behind it
                    CHECK(p.B(mid, mid) > 60);
                    CHECK(p.R(152, mid) > 30 && p.G(152, mid) <= own);         // no holes where its picture has an alpha of 0: it had none before
                    CHECK(p.G(120, mid) > 60 && p.R(120, mid) <= solid.R(120, mid));  // the green one, where the red one is not before it
                    last = p.R(mid, mid);
                }
                look->SetAlpha(0.05f);
                CHECK(s.Draw().R(mid, mid) > none.R(mid, mid) + 15);           // the last of it does not go all at once
                // something else behind it is seen through it, in whatever order they were made
                look->SetAlpha(0.5f);
                Entity behind = s.Add(Cards(device, { { 0.0f, -3.0f, true } }), plain);
                const Picture through = s.Draw();
                CHECK(through.R(mid, mid) > 60 && through.G(mid, mid) > 60);
                s.scene.DestroyEntity(behind);
                look->SetAlpha(0.0f);
                CHECK(count(s.Draw(), none) == 0);
                (void)thing;
            }

        // a cut-out one does not lose all its pixels below a half
        const auto leaf = Look("a leaf that fades", RenderState::Cutout(), picture);
        leaf->GetRenderState().fades = true;
        leaf->SetAlpha(0.3f);
        Stage l(renderer);
        l.Add(Cards(device, { { 0.0f, 0.0f, false } }), leaf);
        const Picture third = l.Draw();
        CHECK(third.R(mid, mid) > 30 && third.B(mid, mid) > 100 && third.B(4, 4) > 200 && third.R(4, 4) < 5);

        // an additive one gives off as much of its light as its alpha says
        auto glow = MaterialFactory::CreateUnlitMaterial("glow");
        glow->SetDiffuseColor({ 0.5f, 0.0f, 0.0f, 1.0f });
        RenderState adds;
        adds.blend = RHI::BlendMode::Additive;
        glow->SetRenderState(adds);
        Stage g(renderer);
        g.Add(Mesh::CreateQuad(device, 3.0f, 3.0f), glow);
        const int whole = g.Draw().R(mid, mid);
        glow->SetAlpha(0.25f);
        CHECK(g.Draw().R(mid, mid) == whole);                                  // it was not told to
        glow->GetRenderState().fades = true;
        const Picture quarter = g.Draw();
        CHECK(quarter.R(mid, mid) < whole - 40 && quarter.R(mid, mid) > 30 && quarter.B(mid, mid) > 200);
        glow->SetAlpha(1.0f);
        CHECK(g.Draw().R(mid, mid) == whole);

        // and a blended one is seen to its end when it fades, and as ever when nobody said so
        const auto soft = Look("soft", RenderState::Blended(), nullptr);
        soft->SetAlpha(0.06f);
        Stage b(renderer);
        b.Add(Mesh::CreateQuad(device, 3.0f, 3.0f), soft);
        CHECK(b.Draw().R(mid, mid) < 5);
        soft->GetRenderState().fades = true;
        CHECK(b.Draw().R(mid, mid) > 15);
    }

    // everything at once for the debug layer: solid, cut-out, blended, a sky, an outline; contact shadows on and off
    {
        Stage s(renderer);
        SceneFactory::CreateDirectionalLight(s.scene, "Sun", { -0.4f, -1.0f, -0.5f }, { 1, 1, 1 }, 2.0f);
        s.Add(Mesh::CreateCube(device, 1.0f), Look("solid", RenderState::Opaque(), nullptr), { -1.5f, 0, 0 });
        s.Add(wrongOrder, cutout, { 0, 1, 0 });
        Entity soft = s.Add(wrongOrder, blended, { 0, -1, 0 });
        s.view->SetHighlights({ Highlight{ static_cast<uint32_t>(soft.Id()), HighlightStyle::Selected } });
        for (const bool on : { true, false, true }) { s.Occlusion(on); s.Draw(); }
        for (const auto method : { AntiAliasing::Temporal, AntiAliasing::Fxaa }) { s.view->SetAntiAliasing(method); s.Draw(); s.Draw(); }
    }

    if (said)
    {
        std::set<int> seen;
        const UINT64 count = said->GetNumStoredMessages();
        for (UINT64 i = 0; i < count; ++i)
        {
            SIZE_T size = 0;
            said->GetMessage(i, nullptr, &size);
            std::vector<uint8_t> bytes(size);
            auto* message = reinterpret_cast<D3D11_MESSAGE*>(bytes.data());
            if (FAILED(said->GetMessage(i, message, &size)) || message->Severity > D3D11_MESSAGE_SEVERITY_WARNING) continue;
            ++fails;
            if (seen.insert(message->ID).second) std::printf("FAIL the debug layer: %s\n", message->pDescription);
        }
        std::printf("the debug layer: %zu different warnings\n", seen.size());
    }
    if (fails) { std::printf("%d check(s) failed\n", fails); return 1; }
    std::printf("transparency tests passed\n");
    return 0;
}
