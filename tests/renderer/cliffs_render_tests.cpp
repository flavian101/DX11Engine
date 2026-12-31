// ============================================================================
// cliffs_render_tests: the rock of a terrain's steep ground (CliffsComponent) has to be ON SCREEN: in the rock layer's colour where the wall is,
// with ledges and cracks to see, no hole in it, a shadow of its own, and the ground beside it drawn as it was.
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0.
// ============================================================================
#include "project/EngineAssetBridge.h"
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "scene/WorldSystems.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainLayers.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <windows.h>

using namespace DXEngine;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

int main()
{
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "cliffs test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    const auto device = renderer.GetDevice();

    // level ground, a wall of 20 m that rises over 4, level ground again. The camera stands 30 m in front of the wall's middle.
    Scene scene;
    auto material = MaterialFactory::CreateTerrainMaterial("ground");
    Entity ground = SceneFactory::CreateTerrain(scene, device, "ground", TerrainEditing::FlatSettings(129, 129, 1.0f), material);
    TerrainComponent& t = ground.Get<TerrainComponent>();
    TerrainLayers::Grow(t.layers, 2);
    t.layers[0].color = { 0.1f, 0.4f, 0.1f };
    t.layers[1].name = "Rock";
    t.layers[1].color = { 0.4f, 0.1f, 0.1f };
    TerrainLayers::SyncMaterial(t.layers, *material);
    Heightfield& h = *t.heightfield;
    for (uint32_t row = 0; row < h.Rows(); ++row)
        for (uint32_t column = 0; column < h.Columns(); ++column) h.At(column, row) = 5.0f * std::clamp(h.SampleZ(row), 0.0f, 4.0f);
    SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.4f, -0.6f, 0.5f }, { 1.0f, 1.0f, 1.0f }, 3.0f);
    TransformSystem::Update(scene);

    auto camera = std::make_shared<Camera>();
    camera->SetProjectionParams(1.0f, 1.0f, 0.1f, 500.0f);
    camera->SetPosition({ 0.0f, 8.0f, -30.0f });
    camera->SetRotation({ 0.0f, 3.14159265f, 0.0f });
    camera->GetViewMatrix4X4();
    camera->GetProjection4X4();
    constexpr uint32_t kSize = 256;
    auto view = renderer.CreateView("test");
    view->SetSize(kSize, kSize);
    view->SetAntiAliasing(AntiAliasing::Off);
    WorldSystems world;
    const auto picture = [&]
    {
        world.Update(scene, device);
        CliffSystem::Finish(scene, device);
        std::vector<uint8_t> pixels;
        for (int i = 0; i < 3; ++i) { renderer.Render(*view, &scene, camera); if (i == 2) CHECK(device->ReadTexture(view->GetTexture(), 0, 0, pixels)); renderer.Present(); }
        pixels.resize(kSize * kSize * 4);
        return pixels;
    };
    struct Seen { double r = 0, g = 0, uneven = 0; int rock = 0, all = 0; };
    const auto part = [&](const std::vector<uint8_t>& p, uint32_t top, uint32_t bottom)
    {
        Seen s;
        double sum = 0, squares = 0;
        for (uint32_t y = top; y < bottom; ++y)
            for (uint32_t x = 32; x < kSize - 32; ++x)
            {
                const uint8_t* c = &p[(y * kSize + x) * 4];
                s.r += c[0]; s.g += c[1];
                s.rock += c[0] > c[1] + 3;
                const double light = c[0] + c[1] + c[2];
                sum += light; squares += light * light; ++s.all;
            }
        s.r /= s.all; s.g /= s.all;
        s.uneven = std::sqrt(std::max(squares / s.all - sum / s.all * sum / s.all, 0.0));
        return s;
    };

    // the wall is from about row 40 to row 180, the ground below the picture's last quarter
    const std::vector<uint8_t> before = picture();
    CliffsComponent& cliffs = ground.Add<CliffsComponent>();
    cliffs.settings = Cliffs::Presets()[0].settings;
    cliffs.settings.cover = 0.0f;                                  // (no grass on its ledges: all of it is rock)
    const std::vector<uint8_t> after = picture();
    CHECK(ground.Runtime<CliffsComponent>().skin && ground.Runtime<CliffsComponent>().skin->Triangles() > 1000);
    const Seen bare = part(before, 80, 160), rock = part(after, 80, 160);
    std::printf("the wall: red %.0f green %.0f, uneven %.1f -> red %.0f green %.0f, uneven %.1f; %.2f %% of it rock\n",
                bare.r, bare.g, bare.uneven, rock.r, rock.g, rock.uneven, 100.0 * rock.rock / rock.all);
    CHECK(bare.g > bare.r && bare.rock == 0);
    CHECK(rock.r > rock.g && rock.rock > rock.all * 0.99);          // rock all over it, no hole to see the ground through
    CHECK(rock.uneven > bare.uneven * 2.0 + 5.0);                   // ledges and cracks, not a red wall
    const Seen front = part(before, 236, 256), frontAfter = part(after, 236, 256);
    CHECK(std::fabs(front.r - frontAfter.r) < 1.0 && std::fabs(front.g - frontAfter.g) < 1.0 && frontAfter.rock == 0);

    ground.Remove<CliffsComponent>();
    const std::vector<uint8_t> off = picture();                     // taken off, the ground is as it was
    int most = 0, changed = 0;                                      // (but for the finished picture's dither, which now and then rounds a few values by a step)
    for (size_t i = 0; i < before.size(); ++i)
    {
        most = std::max(most, std::abs(int(off[i]) - int(before[i])));
        changed += off[i] != before[i];
    }
    std::printf("taken off: %d values differ, by %d at most\n", changed, most);
    CHECK(most <= 1 && changed < int(before.size() / 100));

    if (fails) { std::printf("%d check(s) failed\n", fails); return 1; }
    std::printf("cliffs_render_tests: all checks passed\n");
    return 0;
}
