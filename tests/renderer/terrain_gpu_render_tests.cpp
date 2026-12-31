// ============================================================================
// terrain_gpu_render_tests: the GPU terrain draws the ground an ordinary mesh of it would (TerrainMesh::CreateChunk, every sample a
// vertex: the reference). The same scene is rendered both ways and the pictures are compared pixel by pixel:
//   * every patch at full detail: the same picture (the patch shader rebuilds each vertex exactly: position, normal, tangent, UV)
//   * the usual level of detail: close, with differences only far away
//   * with sun shadows, after a sculpt stroke (only the changed tiles are uploaded), and with a hole cut into the ground
//   * a layer's DISPLACEMENT: the grid goes finer than the samples, the ground visibly moves, no crack opens at any detail, it casts, and
//     back at 0 it is the picture it was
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
#include "resources/texture/ImageLoader.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainMesh.h"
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
#include <fstream>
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

    // A height map for a layer: round bumps, 4 across the image (an uncompressed 32-bit TGA, grey; the layer arrays read the file)
    void WriteBumps(const std::filesystem::path& path, int size)
    {
        std::vector<uint8_t> file(18, 0);
        file[2] = 2;
        file[12] = uint8_t(size & 0xff); file[13] = uint8_t(size >> 8);
        file[14] = uint8_t(size & 0xff); file[15] = uint8_t(size >> 8);
        file[16] = 32;
        file[17] = 0x28;
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x)
            {
                const float u = float(x) / float(size) * 6.2831853f * 4.0f, v = float(y) / float(size) * 6.2831853f * 4.0f;
                const uint8_t g = uint8_t(std::clamp(127.5f + 127.5f * std::sin(u) * std::sin(v), 0.0f, 255.0f));
                file.insert(file.end(), { g, g, g, 255 });
            }
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size()));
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
    view->SetAntiAliasing(AntiAliasing::Off);          // pictures are compared pixel for pixel (temporal anti-aliasing: anti_aliasing_tests)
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
            r.mesh = TerrainMesh::CreateChunk(device, ground, TerrainChunks::Split(ground, TerrainChunks::kMaxCells).at(0), settings.uvRepeat);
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
    CHECK(terrain.Runtime<TerrainComponent>().gpu && terrain.Runtime<TerrainComponent>().gpu->heights && terrain.Runtime<TerrainComponent>().gpu->patch && !terrain.Runtime<TerrainComponent>().gpu->tree.Empty());
    if (terrain.Runtime<TerrainComponent>().gpu && terrain.Runtime<TerrainComponent>().gpu->heights)
    {
        CHECK(terrain.Runtime<TerrainComponent>().gpu->heights->GetWidth() == 259 && terrain.Runtime<TerrainComponent>().gpu->heights->GetHeight() == 259);       // the rim
        CHECK(terrain.Runtime<TerrainComponent>().gpu->holes == nullptr);
        CHECK(terrain.Runtime<TerrainComponent>().gpu->uploads == 1);
        CHECK(!terrain.Runtime<TerrainComponent>().gpu->tree.Empty() && terrain.Runtime<TerrainComponent>().gpu->tree.Levels() >= 2);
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
        const uint32_t uploadsBefore = terrain.Runtime<TerrainComponent>().gpu ? terrain.Runtime<TerrainComponent>().gpu->uploads : 0;
        const std::vector<uint8_t> a = draw(false, 4.0f), b = draw(true, 16.0f);
        CHECK(terrain.Runtime<TerrainComponent>().gpu && terrain.Runtime<TerrainComponent>().gpu->uploads == uploadsBefore && terrain.Runtime<TerrainComponent>().gpu->partialUploads >= 1);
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
        CHECK(terrain.Runtime<TerrainComponent>().gpu && terrain.Runtime<TerrainComponent>().gpu->holes != nullptr);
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

    // ---- a layer's displacement: a height map of bumps (one metre apart) on the first layer, up to 4 m between its black and white
    {
        TerrainComponent& tc = terrain.Get<TerrainComponent>();
        CHECK(!tc.layers.empty());
        const std::filesystem::path bumps = std::filesystem::temp_directory_path() / "dxengine_terrain_bumps.tga";
        WriteBumps(bumps, 64);
        std::shared_ptr<RHI::ITexture> height = ImageLoader::LoadTexture2D(*device, bumps.string(), TextureColorSpace::Linear);
        CHECK(height != nullptr);
        if (!tc.layers.empty() && height)
        {
            tc.layers[0].heightMap = height;
            tc.layers[0].tile = 4.0f;
            TerrainEditing::SyncLayers(scene, terrain, device);
            const std::vector<uint8_t> flat = draw(true, 4.0f), flatCoarse = draw(true, 2.0f);
            CHECK(terrain.Runtime<TerrainComponent>().gpu && terrain.Runtime<TerrainComponent>().gpu->tree.Fine() == 0);              // a height map alone moves nothing: no finer grid

            auto close = std::make_shared<Camera>();             // near the ground, where the bumps are many pixels
            close->SetProjectionParams(1.2f, 1.0f, 0.1f, 1000.0f);
            close->SetRotation({ -0.5f, -2.356f, 0.0f });       // towards the middle, as the first camera
            close->SetPosition({ -60.0f, tc.heightfield->HeightAt(-60.0f, -60.0f) + 6.0f, -60.0f });
            close->GetViewMatrix4X4();
            close->GetProjection4X4();
            const auto drawClose = [&]()
            {
                world.Update(scene, device);
                renderer.SetTerrainDetail(4.0f);
                renderer.Render(*view, &scene, close);
                std::vector<uint8_t> p = Picture(renderer, *view);
                renderer.Present();
                return p;
            };
            const std::vector<uint8_t> closeFlat = drawClose();

            tc.layers[0].displacement = TerrainLayers::kMaxDisplacement;
            const std::vector<uint8_t> moved = draw(true, 4.0f);
            const RenderStatistics ms = view->GetStats();
            CHECK(terrain.Runtime<TerrainComponent>().gpu && terrain.Runtime<TerrainComponent>().gpu->tree.Fine() == 2);              // a 1 m ground: a vertex every 0.25 m up close
            std::printf("displaced: %u patches, triangles %u\n", ms.terrainPatches, ms.trianglesRendered);
            Dump(flat, "displace_off"); Dump(moved, "displace_on");
            const size_t cracks = SeeThrough(flat, moved);
            std::printf("background seen through the displaced ground: %zu pixels\n", cracks);
            CHECK(cracks == 0);
            const std::vector<uint8_t> movedCoarse = draw(true, 2.0f);
            const size_t coarseCracks = SeeThrough(flatCoarse, movedCoarse);
            std::printf("... at the coarsest detail: %zu pixels\n", coarseCracks);
            CHECK(coarseCracks == 0);

            const std::vector<uint8_t> closeMoved = drawClose();
            Dump(closeFlat, "displace_close_off"); Dump(closeMoved, "displace_close_on");
            CHECK(HasGround(closeFlat));
            const Compare bumped = Diff(closeFlat, closeMoved);
            Print("close up, displaced vs not", bumped);
            CHECK(bumped.badShare > 0.02);                        // the bumps show

            sun.Get<LightComponent>().castsShadows = true;
            const std::vector<uint8_t> lit = drawClose();
            const RenderStatistics ls = view->GetStats();
            sun.Get<LightComponent>().castsShadows = false;
            CHECK(ls.shadowCasterDraws > 0 && HasGround(lit));

            tc.layers[0].displacement = 0.0f;                    // off again: the grid of the samples, the picture it was
            const std::vector<uint8_t> back = draw(true, 4.0f);
            CHECK(terrain.Runtime<TerrainComponent>().gpu && terrain.Runtime<TerrainComponent>().gpu->tree.Fine() == 0);
            const Compare same = Diff(flat, back);
            Print("displacement off again vs before", same);
            CHECK(same.worst <= 1 && same.mean < 0.05);           // (one step of colour here and there: the tone mapping's dither moves with time)
        }
        std::error_code ignored;
        std::filesystem::remove(bumps, ignored);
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
