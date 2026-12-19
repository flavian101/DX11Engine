// ============================================================================
// terrain_gpu_render_tests: the GPU terrain draws the ground an ordinary mesh of it would (MeshResource::CreateTerrainChunk, every sample a
// vertex: the reference). The same scene is rendered both ways and the pictures are compared pixel by pixel:
//   * every patch at full detail: the same picture (the patch shader rebuilds each vertex exactly: position, normal, tangent, UV)
//   * the usual level of detail: close, with differences only far away
//   * with sun shadows, after a sculpt stroke (only the changed tiles are uploaded), and with a hole cut into the ground
// The shader files must compile (the cache keeps no error).
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
// ============================================================================
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "renderer/ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainChunks.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainGpu.h"
#include "scene/terrain/TerrainSculpt.h"
#include "scene/TransformSystem.h"
#include "scene/WorldSystems.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <filesystem>
#include <windows.h>

using namespace DXEngine;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    constexpr uint32_t kSize = 256;

    std::vector<uint8_t> Picture(Renderer& renderer, RenderView& view)
    {
        std::vector<uint8_t> pixels;
        RHI::ITexture* texture = view.GetTexture();
        if (!texture || !renderer.GetDevice()->ReadTexture(texture, 0, 0, pixels)) pixels.clear();
        return pixels;
    }

    struct Compare { double mean = 255.0; double badShare = 1.0; int worst = 255; };

    // per pixel: the largest difference of its three channels; 'bad' = over 24 (a visible difference, not rounding)
    Compare Diff(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b)
    {
        Compare c;
        if (a.empty() || a.size() != b.size()) return c;
        double sum = 0.0;
        size_t bad = 0, n = a.size() / 4;
        c.worst = 0;
        for (size_t i = 0; i < n; ++i)
        {
            int d = 0;
            for (int k = 0; k < 3; ++k) d = std::max(d, std::abs(int(a[i * 4 + k]) - int(b[i * 4 + k])));
            sum += d;
            bad += d > 24;
            c.worst = std::max(c.worst, d);
        }
        c.mean = sum / double(n);
        c.badShare = double(bad) / double(n);
        return c;
    }

    void Print(const char* what, const Compare& c)
    {
        std::printf("%-44s mean %.2f, %.3f%% of pixels off by more than 24, worst %d\n", what, c.mean, c.badShare * 100.0, c.worst);
    }

    // TERRAIN_TEST_DUMP=<folder>: the pictures as .bmp files, to look at
    void Dump(const std::vector<uint8_t>& p, const char* name)
    {
        const char* folder = std::getenv("TERRAIN_TEST_DUMP");
        if (!folder || p.size() != size_t(kSize) * kSize * 4) return;
        const std::string path = std::string(folder) + "/" + name + ".bmp";
        FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) return;
        const uint32_t bytes = kSize * kSize * 4;
        BITMAPFILEHEADER file{}; BITMAPINFOHEADER info{};
        file.bfType = 0x4D42; file.bfOffBits = sizeof(file) + sizeof(info); file.bfSize = file.bfOffBits + bytes;
        info.biSize = sizeof(info); info.biWidth = kSize; info.biHeight = -int(kSize); info.biPlanes = 1; info.biBitCount = 32;
        std::vector<uint8_t> bgra(p);
        for (size_t i = 0; i < bgra.size(); i += 4) std::swap(bgra[i], bgra[i + 2]);
        std::fwrite(&file, sizeof(file), 1, f); std::fwrite(&info, sizeof(info), 1, f); std::fwrite(bgra.data(), 1, bytes, f);
        std::fclose(f);
    }

    // Pixels where 'ground' shows the ground but 'other' shows the background (the clear colour, top-left pixel of a picture whose sky is
    // empty) with ground above AND below it in 'other': light coming through a crack between two patches. (A pixel on the far ridge's
    // outline is not one: a coarser ridge is a little lower, and the sky above it is sky in both.)
    size_t SeeThrough(const std::vector<uint8_t>& ground, const std::vector<uint8_t>& other)
    {
        if (ground.empty() || ground.size() != other.size()) return SIZE_MAX;
        const auto isBackground = [&](const std::vector<uint8_t>& p, size_t i)
        { return std::abs(int(p[i]) - int(p[0])) + std::abs(int(p[i + 1]) - int(p[1])) + std::abs(int(p[i + 2]) - int(p[2])) < 6; };
        size_t n = 0;
        const size_t row = size_t(kSize) * 4;
        for (size_t i = 3 * row; i + 3 * row < ground.size(); i += 4)
            if (!isBackground(ground, i) && isBackground(other, i))
            {
                bool above = false, below = false;
                for (size_t k = 1; k <= 3; ++k) { above |= !isBackground(other, i - k * row); below |= !isBackground(other, i + k * row); }
                if (above && below) ++n;
                else std::printf("  (a pixel of the outline at %zu, %zu: not a crack)\n", (i / 4) % kSize, (i / 4) / kSize);
            }
        return n;
    }

    // a picture with something in it (not one flat colour): the ground is really there
    bool HasGround(const std::vector<uint8_t>& p)
    {
        if (p.empty()) return false;
        int lo = 255, hi = 0;
        for (size_t i = 0; i < p.size(); i += 4) { lo = std::min<int>(lo, p[i + 1]); hi = std::max<int>(hi, p[i + 1]); }
        return hi - lo > 40;
    }
}

int main()
{
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());   // .../Editor

    HWND window = CreateWindowExA(0, "STATIC", "gpu terrain test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    const auto device = renderer.GetDevice();

    Scene scene;
    TerrainSettings settings;
    settings.columns = settings.rows = 257;
    settings.spacing = 1.0f;
    settings.amplitude = 30.0f;
    settings.featureSize = 80.0f;
    settings.uvRepeat = 1.0f;
    Entity terrain = SceneFactory::CreateTerrain(scene, device, "Terrain", settings, MaterialFactory::CreateTerrainMaterial("Terrain"));
    CHECK(terrain.IsValid());
    Entity sun = SceneFactory::CreateDirectionalLight(scene, "Sun", { -1.0f, -0.12f, 0.35f }, { 1.0f, 1.0f, 1.0f }, 3.0f);
    TransformSystem::Update(scene);

    // above one corner, looking down across the ground: near ground, far ground and the horizon in one picture
    auto camera = std::make_shared<Camera>();
    camera->SetProjectionParams(1.2f, 1.0f, 0.1f, 1000.0f);
    camera->SetPosition({ -120.0f, 75.0f, -120.0f });
    camera->SetRotation({ -0.45f, -2.356f, 0.0f });
    camera->GetViewMatrix4X4();
    camera->GetProjection4X4();

    auto view = renderer.CreateView("test");
    view->SetSize(kSize, kSize);
    WorldSystems world;
    // gpu: the terrain as it is drawn (its height image, 'range' patches of detail). Else the reference: a mesh of the whole ground as it
    // is now, set on the terrain's renderer (a mesh set on purpose is drawn instead of the ground), with the same material.
    const auto draw = [&](bool gpu, float range)
    {
        world.Update(scene, device);                    // the seams, water and foliage WorldSystems keeps (the renderer makes the height image)
        MeshRendererComponent& r = terrain.Get<MeshRendererComponent>();
        if (!gpu)
        {
            const Heightfield& ground = *terrain.Get<TerrainComponent>().heightfield;
            r.mesh = Mesh::CreateTerrainChunk(device, ground, TerrainChunks::Split(ground, TerrainChunks::kMaxCells).at(0), settings.uvRepeat);
        }
        renderer.SetTerrainDetail(range);
        renderer.Render(*view, &scene, camera);
        std::vector<uint8_t> p = Picture(renderer, *view);
        renderer.Present();
        r.mesh = nullptr;
        return p;
    };

    // ---- the ground on the GPU at all (a frame drawn first: it also hands the material its paint images, which the reference reuses)
    draw(true, 4.0f);
    const TerrainComponent& t = terrain.Get<TerrainComponent>();
    CHECK(t.gpu && t.gpu->heights && t.gpu->patch && !t.gpu->tree.Empty());
    if (t.gpu && t.gpu->heights)
    {
        CHECK(t.gpu->heights->GetWidth() == 259 && t.gpu->heights->GetHeight() == 259);       // the rim
        CHECK(t.gpu->holes == nullptr);
        CHECK(t.gpu->uploads == 1);
        CHECK(!t.gpu->tree.Empty() && t.gpu->tree.Levels() >= 2);
    }

    // ---- every patch at level 0 (the first range reaches past the whole ground): the very same picture
    const std::vector<uint8_t> reference = draw(false, 4.0f);              // (the reference)
    const std::vector<uint8_t> full = draw(true, 16.0f);
    Dump(reference, "mesh"); Dump(full, "patches");
    CHECK(HasGround(reference));
    const RenderStatistics fullStats = view->GetStats();
    std::printf("patches drawn at full detail: %u, triangles %u\n", fullStats.terrainPatches, fullStats.trianglesRendered);
    CHECK(fullStats.terrainPatches > 0);
    {
        const Compare c = Diff(reference, full);
        Print("full detail, patches vs mesh   ", c);
        CHECK(c.mean < 0.5 && c.badShare < 0.001);
    }

    // ---- the usual level of detail: fewer triangles, the same picture but for the far ground
    {
        const std::vector<uint8_t> lod = draw(true, 4.0f);
        const RenderStatistics s = view->GetStats();
        std::printf("patches at the usual detail: %u, triangles %u\n", s.terrainPatches, s.trianglesRendered);
        CHECK(s.terrainPatches > 0 && s.trianglesRendered < fullStats.trianglesRendered);
        const Compare c = Diff(reference, lod);
        Print("usual detail, patches vs mesh   ", c);
        CHECK(c.mean < 3.0 && c.badShare < 0.02);
        const size_t cracks = SeeThrough(reference, lod);
        std::printf("background seen through the ground: %zu pixels\n", cracks);
        CHECK(cracks == 0);
    }

    // ---- the coarsest detail allowed (the finest level reaches 2 patches): every level and its slide on screen at once, and still no crack
    {
        const std::vector<uint8_t> coarse = draw(true, 2.0f);
        const RenderStatistics s = view->GetStats();
        std::printf("patches at the coarsest detail: %u, triangles %u\n", s.terrainPatches, s.trianglesRendered);
        const Compare c = Diff(reference, coarse);
        Print("coarsest detail, patches vs mesh   ", c);
        CHECK(c.mean < 6.0);
        const size_t cracks = SeeThrough(reference, coarse);
        std::printf("background seen through the ground: %zu pixels\n", cracks);
        CHECK(cracks == 0);
    }

    // ---- sun shadows: the terrain casts through the patch's own shadow shader
    sun.Get<LightComponent>().castsShadows = true;
    {
        const std::vector<uint8_t> a = draw(false, 4.0f);
        const RenderStatistics sa = view->GetStats();
        const std::vector<uint8_t> b = draw(true, 16.0f);
        const RenderStatistics sb = view->GetStats();
        std::printf("shadow views %u / %u, caster draws %u / %u (mesh / patches)\n", sa.shadowViews, sb.shadowViews, sa.shadowCasterDraws, sb.shadowCasterDraws);
        CHECK(sb.shadowCasterDraws > 0);
        Dump(a, "shadow_mesh"); Dump(b, "shadow_patches");
        const Compare c = Diff(a, b);
        Print("with shadows, full detail", c);
        CHECK(c.mean < 1.0 && c.badShare < 0.005);
        // the shadows are really there (with the sun this low, most of the dark is slopes turned away from it: shadows add the rest)
        const Compare shadowed = Diff(a, reference);
        Print("shadows on vs off (mesh)", shadowed);
        CHECK(shadowed.mean > 0.1);
    }
    sun.Get<LightComponent>().castsShadows = false;

    // ---- a sculpt stroke: the height image gets only the tiles it wrote
    {
        TerrainBrush brush;
        brush.radius = 12.0f; brush.strength = 1.0f; brush.hardness = 0.5f;
        TerrainEditing::Stroke stroke(scene, terrain, TerrainTool::Raise, brush, -60.0f, -60.0f, device);
        CHECK(stroke.valid());
        for (int i = 0; i < 30; ++i) stroke.Move(-60.0f, -60.0f, 1.0f / 30.0f);
        const uint32_t uploadsBefore = t.gpu ? t.gpu->uploads : 0;
        const std::vector<uint8_t> a = draw(false, 4.0f), b = draw(true, 16.0f);
        CHECK(t.gpu && t.gpu->uploads == uploadsBefore && t.gpu->partialUploads >= 1);
        const Compare c = Diff(a, b);
        Print("after a sculpt stroke, full detail", c);
        CHECK(c.mean < 0.5 && c.badShare < 0.001);
        const Compare raised = Diff(a, reference);
        Print("before vs after the stroke (mesh)", raised);
        CHECK(raised.badShare > 0.001);                 // the stroke shows
        stroke.Finish();
    }

    // ---- a hole: the reference mesh leaves its cells out, the patch's pixel shader cuts them (and the shadow's: below)
    {
        const std::vector<uint8_t> whole = draw(true, 16.0f);
        TerrainBrush brush;
        brush.radius = 6.0f;
        TerrainEditing::HoleStroke holes(scene, terrain, brush, false, device);
        CHECK(holes.valid());
        holes.Move(-55.0f, -40.0f);
        holes.Move(-50.0f, -45.0f);
        CHECK(holes.Finish());
        TerrainGpu::Update(scene, device);             // (what the renderer does before every view)
        CHECK(t.gpu && t.gpu->holes != nullptr);
        const std::vector<uint8_t> a = draw(false, 4.0f), b = draw(true, 16.0f);
        const Compare c = Diff(a, b);
        Print("with a hole, full detail", c);
        CHECK(c.mean < 0.5 && c.badShare < 0.002);
        const Compare cut = Diff(whole, b);
        Print("before vs after the hole (patches)", cut);
        CHECK(cut.badShare > 0.0002);                   // the hole shows (a small one, 70 m away)

        // and in the sun: the patch's shadow leaves the hole out too (ShaderCache::kTerrainPatchHoleCaster), as the mesh's does
        sun.Get<LightComponent>().castsShadows = true;
        const std::vector<uint8_t> sa = draw(false, 16.0f), sb = draw(true, 16.0f);
        sun.Get<LightComponent>().castsShadows = false;
        const Compare lit = Diff(sa, sb);
        Print("with a hole and shadows, full detail", lit);
        CHECK(lit.mean < 1.0 && lit.badShare < 0.005);
    }

    // ---- no shader error anywhere
    if (auto shaders = renderer.GetShaderCache())
    {
        for (const ShaderCompileError& e : shaders->GetErrors()) std::printf("shader error in %s:\n%s\n", e.file.c_str(), e.message.c_str());
        CHECK(shaders->ErrorCount() == 0);
    }

    renderer.Shutdown();
    DestroyWindow(window);
    if (fails) { std::printf("%d check(s) failed\n", fails); return 1; }
    std::printf("All GPU terrain render tests passed\n");
    return 0;
}
