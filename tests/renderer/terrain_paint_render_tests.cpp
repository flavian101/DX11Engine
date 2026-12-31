// ============================================================================
// terrain_paint_render_tests: what the paint brush lays down has to be ON SCREEN, in the picture the renderer draws into
// a texture view (the editor's viewport), not only in the splatmap. A real terrain, a real stroke, a real render, and the
// pixels read back; then the snapshot and restore that Play / Stop do.
// Last, a cliff: its texture has to run up the wall, not smear down it.
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
// ============================================================================
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/terrain/Heightfield.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSnapshot.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainLayerArrays.h"
#include "resources/texture/ImageLoader.h"
#include "scene/terrain/TerrainSculpt.h"
#include "scene/TransformSystem.h"
#include "scene/scatter/ScatterPainting.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/WorldSystems.h"
#include <algorithm>
#include <array>
#include <functional>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <windows.h>

using namespace DXEngine;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    struct Pixel { int r = 0, g = 0, b = 0; };

    // one pixel of the middle row of the view's picture
    Pixel Sample(Renderer& renderer, RenderView& view, uint32_t column)
    {
        std::vector<uint8_t> pixels;
        RHI::ITexture* texture = view.GetTexture();
        if (!texture || !renderer.GetDevice()->ReadTexture(texture, 0, 0, pixels) || pixels.empty()) return {};
        const size_t at = (static_cast<size_t>(texture->GetHeight() / 2) * texture->GetWidth() + column) * 4;
        return { pixels[at], pixels[at + 1], pixels[at + 2] };
    }

    int Difference(const Pixel& a, const Pixel& b) { return std::abs(a.r - b.r) + std::abs(a.g - b.g) + std::abs(a.b - b.b); }

    void Print(const char* when, const Pixel& p) { std::printf("%-16s %3d %3d %3d\n", when, p.r, p.g, p.b); }

    // How often the picture turns from light to dark or back, going down the middle half of its centre column.
    int Bands(Renderer& renderer, RenderView& view)
    {
        std::vector<uint8_t> pixels;
        RHI::ITexture* texture = view.GetTexture();
        if (!texture || !renderer.GetDevice()->ReadTexture(texture, 0, 0, pixels) || pixels.empty()) return 0;
        const uint32_t width = texture->GetWidth(), height = texture->GetHeight();
        std::vector<int> column;
        for (uint32_t y = height / 4; y < height * 3 / 4; ++y)
        {
            const size_t at = (static_cast<size_t>(y) * width + width / 2) * 4;
            column.push_back(pixels[at] + pixels[at + 1] + pixels[at + 2]);
        }
        const auto [low, high] = std::minmax_element(column.begin(), column.end());
        if (*high - *low < 90) return 0;                        // one flat colour: no bands
        const int middle = (*low + *high) / 2;
        int bands = 0;
        for (size_t i = 1; i < column.size(); ++i)
            if ((column[i] > middle) != (column[i - 1] > middle)) ++bands;
        return bands;
    }

    // A picture as a file (.tga), its rows from the top: a terrain layer's images are read from the files its textures were loaded from.
    std::shared_ptr<RHI::ITexture> LayerImage(const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::filesystem::path& path, TextureSlot slot,
                                              int size, const std::function<std::array<uint8_t, 3>(int, int)>& pixel)
    {
        std::vector<uint8_t> file(18, 0);
        file[2] = 2;
        file[12] = file[14] = uint8_t(size);
        file[16] = 32;
        file[17] = 0x28;
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x)
            {
                const std::array<uint8_t, 3> c = pixel(x, y);
                file.insert(file.end(), { c[2], c[1], c[0], 255 });
            }
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size()));
        return ImageLoader::LoadForSlot(*device, path.string(), slot);
    }
}

int main()
{
    UseBuiltinComponents();
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());   // .../Editor

    HWND window = CreateWindowExA(0, "STATIC", "terrain paint test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    const auto device = renderer.GetDevice();

    Scene scene;
    const TerrainSettings settings = TerrainEditing::FlatSettings(129, 129, 1.0f);
    Entity terrain = SceneFactory::CreateTerrain(scene, device, "Terrain", settings, MaterialFactory::CreateTerrainMaterial("Terrain"));
    CHECK(terrain.IsValid());
    SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.2f, -1.0f, 0.2f }, { 1.0f, 1.0f, 1.0f }, 3.0f);
    TransformSystem::Update(scene);

    // looking down from 40 m: the picture spans about 44 m of ground
    auto camera = std::make_shared<Camera>();
    camera->SetProjectionParams(1.0f, 1.0f, 0.1f, 500.0f);
    camera->SetPosition({ 0.0f, 40.0f, 0.0f });
    camera->SetRotation({ -1.5f, 0.0f, 0.0f });
    camera->GetViewMatrix4X4();      // the renderer reads the cached matrices: bring them up to date, as the camera controller does
    camera->GetProjection4X4();

    auto view = renderer.CreateView("test");
    view->SetSize(128, 128);
    view->SetAntiAliasing(AntiAliasing::Off);          // pictures are compared pixel for pixel (temporal anti-aliasing: anti_aliasing_tests)
    constexpr uint32_t kCentre = 64, kOutside = 20;          // under the brush, and about 15 m from it
    std::shared_ptr<const FoliageModels> shapes;             // the built-in rocks and plants, made on this GPU the first time
    const auto draw = [&](uint32_t column)
    {
        ScatterSystem::Finish(scene, shapes, device);                   // (what WorldSystems does each frame, and waits for it)
        renderer.Render(*view, &scene, camera);
        const Pixel p = Sample(renderer, *view, column);
        renderer.Present();
        return p;
    };

    const Pixel grass = draw(kCentre), grassOutside = draw(kOutside);
    Print("fresh ground", grass);
    CHECK(grass.g > grass.r && grass.g > grass.b);

    // the flat colour of a layer is the material's own: a biome preset or the picker changes it
    {
        Material& look = *terrain.Get<MeshRendererComponent>().materials[0];
        const DirectX::XMFLOAT4 usual = look.GetProperties().terrainColor[0];
        look.SetTerrainColor(0, { 0.6f, 0.05f, 0.05f });
        const Pixel red = draw(kCentre);
        Print("another colour", red);
        CHECK(red.r > red.g && red.r > red.b);
        look.SetTerrainColor(0, { usual.x, usual.y, usual.z });
        CHECK(Difference(draw(kCentre), grass) < 8);
    }

    TerrainBrush brush;
    brush.radius = 8.0f; brush.strength = 1.0f; brush.hardness = 1.0f;
    TerrainEditing::PaintStroke stroke(scene, terrain, 3, brush, device);       // sand
    CHECK(stroke.valid());
    stroke.Move(0.0f, 0.0f, 1.0f / 200.0f);                                    // a breath of it
    const Pixel faint = draw(kCentre);
    Print("a breath", faint);
    for (int i = 0; i < 60; ++i) stroke.Move(0.0f, 0.0f, 1.0f / 60.0f);

    const Pixel during = draw(kCentre);
    Print("while painting", during);
    CHECK(Difference(faint, grass) * 6 < Difference(during, grass));           // a little paint shows a little (no layer has an image here)
    CHECK(Difference(during, grass) > 40);
    CHECK(during.r > during.g);                                                // sand, not grass
    CHECK(Difference(draw(kOutside), grassOutside) < 8);

    CHECK(stroke.Finish());
    CHECK(Difference(draw(kCentre), during) < 8);

    // a second stroke, away from the first: only its rectangle is uploaded, and it has to land where the brush was; then undo it
    {
        ModelLibrary models;
        ModelImporter importer;
        Assets::ImportLog log;
        const std::string root = std::filesystem::current_path().generic_string();
        SceneSnapshot before;
        EngineAssetBridge take(device, models, importer, log, root);
        CHECK(before.Take(scene, take).ok);

        TerrainEditing::PaintStroke second(scene, terrain, 4, brush, device);      // snow, about 15 m to one side
        for (int i = 0; i < 60; ++i) second.Move(15.0f, 0.0f, 1.0f / 60.0f);
        CHECK(second.Finish());
        Print("second stroke", draw(kOutside));
        CHECK(Difference(draw(kOutside), grassOutside) > 40);
        CHECK(Difference(draw(kCentre), during) < 8);

        EngineAssetBridge back(device, models, importer, log, root);
        CHECK(before.Restore(scene, back).ok);
        TransformSystem::Update(scene);
        Print("undone", draw(kOutside));
        CHECK(Difference(draw(kOutside), grassOutside) < 8);
        CHECK(Difference(draw(kCentre), during) < 8);
        terrain = Entity();
        for (auto [id, component] : scene.Registry().view<TerrainComponent>().each()) terrain = scene.Wrap(id);
    }

    // F1 and F1 again: the scene is snapshotted for the play session and put back from it
    {
        ModelLibrary models;
        ModelImporter importer;
        Assets::ImportLog log;
        const std::string root = std::filesystem::current_path().generic_string();
        SceneSnapshot snapshot;
        EngineAssetBridge take(device, models, importer, log, root);
        CHECK(snapshot.Take(scene, take).ok);
        const Pixel playing = draw(kCentre);
        Print("playing", playing);
        CHECK(Difference(playing, during) < 8);

        EngineAssetBridge back(device, models, importer, log, root);
        CHECK(snapshot.Restore(scene, back).ok);
        TransformSystem::Update(scene);
        const Pixel restored = draw(kCentre);
        Print("back to editing", restored);
        CHECK(Difference(restored, during) < 8);
        CHECK(Difference(draw(kOutside), grassOutside) < 8);
    }

    // a Scatter: rocks painted under the camera are in the picture, come back from the play session, and undo takes them away
    {
        Entity ground;
        for (auto [id, component] : scene.Registry().view<TerrainComponent>().each()) ground = scene.Wrap(id);
        ModelLibrary models;
        ModelImporter importer;
        Assets::ImportLog log;
        const std::string root = std::filesystem::current_path().generic_string();
        SceneSnapshot before;
        EngineAssetBridge take(device, models, importer, log, root);
        CHECK(before.Take(scene, take).ok);

        const Pixel bare = draw(kCentre);
        Entity cover = scene.CreateEntity("rocks");
        {
            ScatterComponent& s = cover.Add<ScatterComponent>();
            s.surfaces.push_back(scene.GetUuid(ground));
            ScatterItem boulder = ScatterComponent::ItemOf("rock");
            boulder.minScale = boulder.maxScale = 5.0f;                          // boulders, so that one is under any pixel
            boulder.spacing = 1.0f;
            boulder.density = 0.0f;
            const uint32_t item = s.AddItem(boulder)->id;
            ScatterPainting::Dab dab;                                           // only where the brush was
            dab.radius = brush.radius;
            TransformSystem::Update(scene);
            ScatterSystem::Finish(scene, shapes, device);                       // (what it covers)
            CHECK(ScatterPainting::Apply(cover, std::vector<uint32_t>{ item }, dab));
        }
        const Pixel rocky = draw(kCentre);
        Print("rocks", rocky);
        CHECK(Difference(rocky, bare) > 20);

        SceneSnapshot scattered;
        EngineAssetBridge keep(device, models, importer, log, root);
        CHECK(scattered.Take(scene, keep).ok);
        EngineAssetBridge play(device, models, importer, log, root);
        CHECK(scattered.Restore(scene, play).ok);
        TransformSystem::Update(scene);
        CHECK(Difference(draw(kCentre), rocky) < 8);
        size_t scatters = 0;
        for (auto [id, s] : scene.Registry().view<ScatterComponent>().each())
        {
            CHECK(RuntimeOf<ScatterComponent>(scene.Registry(), id).Count() > 0 && s.items[0].maxScale == 5.0f && !s.masks.empty());      // the rules and the paint are saved with the scene
            ++scatters;
        }
        CHECK(scatters == 1);
        EngineAssetBridge back(device, models, importer, log, root);
        CHECK(before.Restore(scene, back).ok);
        TransformSystem::Update(scene);
        Print("rocks undone", draw(kCentre));
        CHECK(Difference(draw(kCentre), bare) < 8);
    }

    // water over a dug pit: it hides the bed where deep, lets it show where shallow, leaves the ground above it alone (it is depth
    // tested), and comes back from the play session as water
    {
        Scene lake;
        Entity bed = SceneFactory::CreateTerrain(lake, device, "bed", TerrainEditing::FlatSettings(129, 129, 1.0f), MaterialFactory::CreateTerrainMaterial("t"));
        SceneFactory::CreateDirectionalLight(lake, "Sun", { -0.2f, -1.0f, 0.2f }, { 1.0f, 1.0f, 1.0f }, 3.0f);
        TerrainBrush dig;
        dig.radius = 12.0f; dig.strength = 1.0f; dig.hardness = 0.6f;
        TerrainEditing::Stroke pit(lake, bed, TerrainTool::Lower, dig, 0.0f, 0.0f, device);
        for (int i = 0; i < 4; ++i) pit.Move(0.0f, 0.0f, 0.25f);
        CHECK(pit.Finish());
        TransformSystem::Update(lake);
        const auto shot = [&](uint32_t column)
        {
            renderer.Render(*view, &lake, camera);
            const Pixel p = Sample(renderer, *view, column);
            renderer.Present();
            return p;
        };
        const Pixel dry = shot(kCentre), ground = shot(kOutside);

        Entity water = lake.CreateEntity("water");
        MeshRendererComponent& surface = water.Add<MeshRendererComponent>();
        surface.mesh = Mesh::CreatePlane(device, 128.0f, 128.0f);
        surface.materials = { MaterialFactory::CreateWaterMaterial() };
        surface.castsShadows = false;
        water.Get<TransformComponent>().position.y = -0.3f;
        TransformSystem::Update(lake);
        const Pixel deep = shot(kCentre);
        Print("dry pit", dry);
        Print("deep water", deep);
        CHECK(Difference(deep, dry) > 30);
        CHECK(deep.b > deep.r && deep.g > deep.r);                            // blue-green
        CHECK(Difference(shot(kOutside), ground) < 8);                        // the ground above the water level is not touched

        ModelLibrary models;
        ModelImporter importer;
        Assets::ImportLog log;
        const std::string root = std::filesystem::current_path().generic_string();
        SceneSnapshot snapshot;
        EngineAssetBridge take(device, models, importer, log, root);
        CHECK(snapshot.Take(lake, take).ok);
        EngineAssetBridge back(device, models, importer, log, root);
        CHECK(snapshot.Restore(lake, back).ok);
        TransformSystem::Update(lake);
        CHECK(Difference(shot(kCentre), deep) < 16);                          // (its ripples move with the clock)

        for (auto [id, transform, mesh] : lake.Registry().view<TransformComponent, MeshRendererComponent>().each())
            if (!mesh.materials.empty() && mesh.materials[0] && mesh.materials[0]->GetShadingModel() == ShadingModel::Water)
                transform.position.y = -7.7f;                                  // a puddle on the floor of the pit
        TransformSystem::Update(lake);
        const Pixel shallow = shot(kCentre);
        Print("shallow water", shallow);
        CHECK(Difference(shallow, dry) < Difference(deep, dry));              // the bed shows through
    }

    // a hole cut in the ground shows what is under it, and the ground around it stays
    {
        Scene dug;
        Entity bed = SceneFactory::CreateTerrain(dug, device, "bed", TerrainEditing::FlatSettings(129, 129, 1.0f), MaterialFactory::CreateTerrainMaterial("t"));
        SceneFactory::CreateDirectionalLight(dug, "Sun", { -0.2f, -1.0f, 0.2f }, { 1.0f, 1.0f, 1.0f }, 3.0f);
        auto red = MaterialFactory::CreateLitMaterial("red");
        red->SetDiffuseColor({ 0.8f, 0.05f, 0.05f, 1.0f });
        Entity below = SceneFactory::CreatePlane(dug, device, "floor", 60.0f, 60.0f, red);
        below.Get<TransformComponent>().position.y = -3.0f;
        TransformSystem::Update(dug);
        const auto shot = [&](uint32_t column)
        {
            renderer.Render(*view, &dug, camera);
            const Pixel p = Sample(renderer, *view, column);
            renderer.Present();
            return p;
        };
        const Pixel whole = shot(kCentre), ground = shot(kOutside);
        TerrainBrush brush;
        brush.radius = 8.0f;
        TerrainEditing::HoleStroke cut(dug, bed, brush, false, device);
        CHECK(cut.Move(0.0f, 0.0f) && cut.Finish());
        TransformSystem::Update(dug);
        const Pixel open = shot(kCentre);
        Print("whole ground", whole);
        Print("through the hole", open);
        CHECK(open.r > open.g + 30 && open.r > whole.r + 30);                  // the red floor under the ground
        CHECK(Difference(shot(kOutside), ground) < 8);
    }

    // layer rules go through the same images: snow above a line the whole flat ground is over
    {
        Entity ground;
        for (auto [id, component] : scene.Registry().view<TerrainComponent>().each()) ground = scene.Wrap(id);
        TerrainLayers::Grow(ground.Get<TerrainComponent>().layers, 5);
        TerrainLayerRule& snow = ground.Get<TerrainComponent>().layers[4].rule;
        snow.enabled = true;
        snow.useMinHeight = true;
        snow.minHeight = -20.0f;
        CHECK(TerrainEditing::ApplyRules(scene, ground, device));
        const Pixel ruled = draw(kOutside);
        Print("rules applied", ruled);
        CHECK(Difference(ruled, grassOutside) > 40);
        CHECK(Difference(draw(kCentre), ruled) < 8);      // what was painted by hand is replaced
    }

    // cliffs: a texture keeps its size up a wall instead of being smeared down it. Striped ground, a 20 m wall that rises over 2 m,
    // looked at head on: the stripes have to cross the wall. (Seen only from above, its texture coordinate would hardly change.)
    {
        const std::filesystem::path folder = std::filesystem::temp_directory_path();
        const std::filesystem::path files[] = { folder / "dxengine_paint_stripes.tga", folder / "dxengine_paint_up.tga", folder / "dxengine_paint_down.tga" };
        const auto bump = [](uint8_t green) { return [green](int, int) { return std::array<uint8_t, 3>{ 128, green, 218 }; }; };
        const auto striped = LayerImage(device, files[0], TerrainAlbedoSlot(0), 64, [](int, int y) { const uint8_t v = y < 32 ? 255 : 0; return std::array<uint8_t, 3>{ v, v, v }; });   // the lower half black
        const auto up = LayerImage(device, files[1], TerrainNormalSlot(0), 4, bump(218)), down = LayerImage(device, files[2], TerrainNormalSlot(0), 4, bump(38));
        CHECK(striped && up && down);

        // the wall faces -z, then +x (both towards the sun); the camera stands 25 m in front of it
        const struct { const char* name; bool alongX; float cameraX, cameraZ, yaw; } walls[] = {
            { "wall facing -z", false,  0.0f, -25.0f, 3.14159265f },
            { "wall facing +x", true,  27.0f,   0.0f, 1.57079633f },
        };
        for (const auto& wall : walls)
        {
            Scene cliffs;
            auto material = MaterialFactory::CreateTerrainMaterial("cliffs");
            Entity ground = SceneFactory::CreateTerrain(cliffs, device, "cliff", settings, material);
            TerrainComponent& t = ground.Get<TerrainComponent>();
            CHECK(!t.layers.empty());
            if (t.layers.empty()) continue;
            t.layers[0].albedo = striped;
            t.layers[0].tile = 8.0f;
            TerrainLayers::SyncMaterial(t.layers, *material);
            TerrainLayerArrays::Update(cliffs, device);                             // (what WorldSystems does each frame)
            Heightfield& h = *t.heightfield;
            for (uint32_t row = 0; row < h.Rows(); ++row)
                for (uint32_t column = 0; column < h.Columns(); ++column)
                {
                    const float into = wall.alongX ? 2.0f - h.SampleX(column) : h.SampleZ(row);
                    h.At(column, row) = 10.0f * std::clamp(into, 0.0f, 2.0f);
                }
            SceneFactory::CreateDirectionalLight(cliffs, "Sun", { -0.3f, -0.6f, 0.5f }, { 1.0f, 1.0f, 1.0f }, 3.0f);
            TransformSystem::Update(cliffs);

            camera->SetPosition({ wall.cameraX, 10.0f, wall.cameraZ });
            camera->SetRotation({ 0.0f, wall.yaw, 0.0f });
            camera->GetViewMatrix4X4();
            camera->GetProjection4X4();
            renderer.Render(*view, &cliffs, camera);
            const int bands = Bands(renderer, *view);
            renderer.Present();
            std::printf("%-16s %d stripe edges up the wall\n", wall.name, bands);
            CHECK(bands >= 2);

            // a normal map up there is the right way up: bumps that face up catch more of the sun (which is above) than bumps that face down
            t.layers[0].albedo = nullptr;
            const auto litWith = [&](const std::shared_ptr<RHI::ITexture>& normal)
            {
                t.layers[0].normal = normal;
                TerrainLayerArrays::Update(cliffs, device);
                renderer.Render(*view, &cliffs, camera);
                const Pixel p = Sample(renderer, *view, kCentre);
                renderer.Present();
                return p;
            };
            const Pixel facingUp = litWith(up), facingDown = litWith(down);
            std::printf("%-16s bumps facing up %d, down %d\n", wall.name, facingUp.g, facingDown.g);
            CHECK(facingUp.g > facingDown.g + 15);
        }
        std::error_code ignored;
        for (const std::filesystem::path& file : files) std::filesystem::remove(file, ignored);
    }

    // natural variation: without it the picture on the ground comes back every repeat; with it no longer, and the ground is about as light as before
    {
        const std::filesystem::path file = std::filesystem::temp_directory_path() / "dxengine_paint_spots.tga";
        const auto spots = LayerImage(device, file, TerrainAlbedoSlot(0), 64, [](int x, int y)
        {
            const uint32_t h = (uint32_t(x / 8) * 2654435761u + uint32_t(y / 8) * 40503u) ^ 0x5bd1e995u;
            const uint8_t v = static_cast<uint8_t>(60 + ((h ^ (h >> 15)) * 2246822519u >> 24) / 2);
            return std::array<uint8_t, 3>{ v, v, v };
        });
        CHECK(spots != nullptr);
        Scene varied;
        auto material = MaterialFactory::CreateTerrainMaterial("varied");
        Entity ground = SceneFactory::CreateTerrain(varied, device, "varied", settings, material);
        TerrainComponent& t = ground.Get<TerrainComponent>();
        constexpr int kRepeat = 24;                                  // pixels: the picture is 128 across and shows 2 * 40 m * tan(half a radian)
        t.layers[0].albedo = spots;
        t.layers[0].tile = 2.0f * 40.0f * std::tan(0.5f) * kRepeat / 128.0f;
        TerrainLayers::SyncMaterial(t.layers, *material);
        SceneFactory::CreateDirectionalLight(varied, "Sun", { -0.2f, -1.0f, 0.2f }, { 1.0f, 1.0f, 1.0f }, 3.0f);
        TransformSystem::Update(varied);
        camera->SetPosition({ 0.0f, 40.0f, 0.0f });
        camera->SetRotation({ -1.5f, 0.0f, 0.0f });
        camera->GetViewMatrix4X4();
        camera->GetProjection4X4();
        // how alike the picture is to itself a repeat further on (1 = the same), and its mean
        const auto look = [&](float variation, double& mean)
        {
            t.variation = variation;
            TerrainLayerArrays::Update(varied, device);
            renderer.Render(*view, &varied, camera);
            std::vector<uint8_t> p;
            const bool read = renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, p);
            renderer.Present();
            CHECK(read && p.size() >= 128 * 128 * 4);
            if (!read) return 0.0;
            double a = 0, b = 0, aa = 0, bb = 0, ab = 0, n = 0;
            for (int y = 56; y < 72; ++y)
                for (int x = 0; x + kRepeat < 128; ++x)
                {
                    const double u = p[(y * 128 + x) * 4 + 1], v = p[(y * 128 + x + kRepeat) * 4 + 1];
                    a += u; b += v; aa += u * u; bb += v * v; ab += u * v; ++n;
                }
            mean = a / n;
            return (ab / n - a / n * b / n) / std::sqrt(std::max((aa / n - a / n * a / n) * (bb / n - b / n * b / n), 1e-9));
        };
        double plain = 0.0, other = 0.0;
        const double same = look(0.0f, plain), changed = look(1.0f, other);
        std::printf("a repeat further on: %.2f alike; varied %.2f (mean %.0f -> %.0f)\n", same, changed, plain, other);
        CHECK(same > 0.9 && changed < 0.7 && std::fabs(other - plain) < plain * 0.3);
        std::error_code ignored;
        std::filesystem::remove(file, ignored);
    }

    // fog: it takes the ground towards its own colour, more with distance, and nothing when it is switched off
    {
        camera->SetPosition({ 0.0f, 40.0f, 0.0f });
        camera->SetRotation({ -1.5f, 0.0f, 0.0f });
        camera->GetViewMatrix4X4();
        camera->GetProjection4X4();
        const Pixel clear = draw(kCentre);
        const RenderEnvironment before = renderer.GetEnvironment();
        RenderEnvironment env = before;
        env.fog.enabled = true;
        env.fog.skyColor = false;
        env.fog.color = { 1.0f, 0.0f, 0.0f };
        env.fog.sunGlow = 0.0f;
        env.fog.heightFalloff = 0.0f;
        env.fog.start = 0.0f;
        const auto redAt = [&](float density, float start)
        {
            env.fog.density = density;
            env.fog.start = start;
            renderer.SetEnvironment(env);
            return draw(kCentre);
        };
        const Pixel thin = redAt(0.01f, 0.0f), thick = redAt(0.2f, 0.0f), beyond = redAt(0.2f, 100.0f);
        Print("thin fog", thin);
        Print("thick fog", thick);
        CHECK(thin.r - thin.g > clear.r - clear.g + 10);             // (bright snow: the tone curve squeezes the difference)
        CHECK(thick.g < 20 && thick.r > thin.r);                     // 40 m of thick fog: nothing but its colour
        CHECK(Difference(beyond, clear) < 8);                        // it starts past the ground
        // the fog lies low: with its base far below, the ground is above almost all of it
        env.fog.heightFalloff = 0.2f;
        env.fog.baseHeight = -100.0f;
        CHECK(Difference(redAt(0.2f, 0.0f), clear) < 8);
        renderer.SetEnvironment(before);
        CHECK(Difference(draw(kCentre), clear) < 8);
    }

    // ... and the shaders that are not the ground: unlit, emissive and the sky all let the fog in front of them
    {
        camera->SetPosition({ 0.0f, 0.0f, 10.0f });
        camera->SetRotation({ 0.0f, 0.0f, 0.0f });             // looking towards -z
        camera->GetViewMatrix4X4();
        camera->GetProjection4X4();
        const RenderEnvironment before = renderer.GetEnvironment();
        RenderEnvironment foggy = before;
        foggy.fog.enabled = true;
        foggy.fog.skyColor = false;
        foggy.fog.color = { 0.0f, 0.0f, 1.0f };
        foggy.fog.sunGlow = 0.0f;
        foggy.fog.heightFalloff = 0.0f;
        foggy.fog.start = 0.0f;
        foggy.fog.density = 2.0f;                                // (a bright emitter shows through anything less)

        const struct { const char* name; std::shared_ptr<Material> material; bool sky; } things[] = {
            { "unlit",    MaterialFactory::CreateUnlitMaterial(),    false },
            { "emissive", MaterialFactory::CreateEmissiveMaterial(), false },
            { "sky",      MaterialFactory::CreateSkyboxMaterial(),   true },
        };
        for (const auto& thing : things)
        {
            Scene one;
            Entity entity = one.CreateEntity(thing.name);
            MeshRendererComponent& mesh = entity.Add<MeshRendererComponent>();
            mesh.mesh = Mesh::CreateCube(device, thing.sky ? 1.0f : 4.0f);
            mesh.materials = { thing.material };
            if (thing.sky) entity.Add<SkyboxComponent>();
            TransformSystem::Update(one);
            const auto shot = [&](const RenderEnvironment& env)
            {
                renderer.SetEnvironment(env);
                renderer.Render(*view, &one, camera);
                const Pixel p = Sample(renderer, *view, kCentre);
                renderer.Present();
                return p;
            };
            const Pixel clear = shot(before), hidden = shot(foggy);
            std::printf("%-16s clear %3d %3d %3d, in fog %3d %3d %3d\n", thing.name, clear.r, clear.g, clear.b, hidden.r, hidden.g, hidden.b);
            CHECK(hidden.b > 200 && hidden.r < 30 && hidden.g < 30);         // nothing left but the blue of the fog
        }
        renderer.SetEnvironment(before);
    }

    view.reset();
    renderer.Shutdown();
    DestroyWindow(window);
    if (fails) { std::printf("%d check(s) failed\n", fails); return 1; }
    std::printf("terrain_paint_render_tests passed\n");
    return 0;
}
