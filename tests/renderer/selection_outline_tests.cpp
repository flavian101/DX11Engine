// ============================================================================
// selection_outline_tests: the outline an editor draws around what is selected (SelectionOutlinePass). A real scene, a real render
// into a texture view, the pixels read back:
//   - the pixels just outside the selected cube turn the outline colour; the cube itself and the rest are untouched (no tint: a material
//     being edited shows its true colours)
//   - where a wall hides part of the cube, the outline is still there, but fainter
//   - one thing of a Scatter is outlined alone: not its neighbours, which are drawn in the same instanced draw
//   - Hover is a different colour; a view without highlights is the plain picture; a highlight of an entity with no mesh draws nothing
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
// ============================================================================
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "renderer/Core/RenderView.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/scatter/ScatterEditing.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterSystem.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <windows.h>

using namespace DXEngine;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    constexpr uint32_t kSize = 128;

    struct Picture
    {
        std::vector<uint8_t> rgba;
        int R(uint32_t x, uint32_t y) const { return rgba[(y * kSize + x) * 4 + 0]; }
        int G(uint32_t x, uint32_t y) const { return rgba[(y * kSize + x) * 4 + 1]; }
        int B(uint32_t x, uint32_t y) const { return rgba[(y * kSize + x) * 4 + 2]; }
        int Difference(const Picture& o, uint32_t x, uint32_t y) const
        {
            return std::abs(R(x, y) - o.R(x, y)) + std::abs(G(x, y) - o.G(x, y)) + std::abs(B(x, y) - o.B(x, y));
        }
    };

    Picture Draw(Renderer& renderer, RenderView& view, Scene& scene, const std::shared_ptr<Camera>& camera)
    {
        TransformSystem::Update(scene);
        renderer.Render(view, &scene, camera);
        Picture p;
        renderer.GetDevice()->ReadTexture(view.GetTexture(), 0, 0, p.rgba);
        renderer.Present();
        if (p.rgba.size() < kSize * kSize * 4) p.rgba.assign(kSize * kSize * 4, 0);
        return p;
    }

    // Which pixels the cube covers: where the picture with it differs from the one without it.
    std::vector<bool> Coverage(const Picture& with, const Picture& without)
    {
        std::vector<bool> covered(kSize * kSize);
        for (uint32_t y = 0; y < kSize; ++y)
            for (uint32_t x = 0; x < kSize; ++x) covered[y * kSize + x] = with.Difference(without, x, y) > 24;
        return covered;
    }

    // Distance in pixels (up to 'limit') from (x, y) to the nearest covered pixel; limit + 1 when none is that near.
    int DistanceToCovered(const std::vector<bool>& covered, uint32_t x, uint32_t y, int limit)
    {
        int best = limit + 1;
        for (int dy = -limit; dy <= limit; ++dy)
            for (int dx = -limit; dx <= limit; ++dx)
            {
                const int px = static_cast<int>(x) + dx, py = static_cast<int>(y) + dy;
                if (px < 0 || py < 0 || px >= static_cast<int>(kSize) || py >= static_cast<int>(kSize)) continue;
                if (covered[py * kSize + px]) best = std::min(best, std::max(std::abs(dx), std::abs(dy)));
            }
        return best;
    }

    // How orange a pixel became compared with the plain picture: red up, blue down.
    int Orange(const Picture& p, const Picture& plain, uint32_t x, uint32_t y)
    {
        return (p.R(x, y) - plain.R(x, y)) - (p.B(x, y) - plain.B(x, y));
    }
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());

    HWND window = CreateWindowExA(0, "STATIC", "selection outline test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    const auto device = renderer.GetDevice();

    Scene scene;
    SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.3f, -1.0f, 0.4f }, { 1.0f, 1.0f, 1.0f }, 2.0f);
    Entity cube = SceneFactory::CreateCube(scene, device, "Cube", 2.0f, MaterialFactory::CreateLitMaterial("Cube"));
    auto wallLook = MaterialFactory::CreateLitMaterial("Wall");
    wallLook->SetDiffuseColor({ 0.1f, 0.6f, 0.1f, 1.0f });                    // green: told apart from the cube in the picture
    wallLook->SetEmissiveColor({ 0.0f, 0.3f, 0.0f, 1.0f });
    Entity wall = SceneFactory::CreateCube(scene, device, "Wall", 1.0f, wallLook);
    wall.Get<TransformComponent>().position = { -1.0f, 0.0f, 2.0f };          // in front of one half of the cube
    wall.Get<TransformComponent>().scale = { 2.0f, 4.0f, 0.2f };
    Entity light = SceneFactory::CreatePointLight(scene, "Lamp", { 0.0f, 3.0f, 0.0f }, { 1.0f, 1.0f, 1.0f }, 1.0f, 5.0f);

    auto camera = std::make_shared<Camera>();
    camera->SetProjectionParams(0.9f, 1.0f, 0.1f, 100.0f);
    camera->SetPosition({ 0.0f, 0.0f, 6.0f });
    camera->SetRotation({ 0.0f, 0.0f, 0.0f });                                   // looking down -z (Camera's forward), at the cube
    camera->GetViewMatrix4X4();
    camera->GetProjection4X4();

    auto view = renderer.CreateView("outline");
    view->SetSize(static_cast<int>(kSize), static_cast<int>(kSize));
    view->SetAntiAliasing(AntiAliasing::Off);          // pictures are compared pixel for pixel (temporal anti-aliasing: anti_aliasing_tests)
    view->SetClearColor(0.0f, 0.0f, 0.0f);

    // the cube's coverage, from the pictures with and without it (the wall hidden too, so all of the cube shows)
    wall.Get<MeshRendererComponent>().visible = false;
    const Picture bare = Draw(renderer, *view, scene, camera);
    cube.Get<MeshRendererComponent>().visible = false;
    const Picture empty = Draw(renderer, *view, scene, camera);
    cube.Get<MeshRendererComponent>().visible = true;
    std::printf("centre with the cube %d %d %d, without %d %d %d, read %zu bytes\n", bare.R(64, 64), bare.G(64, 64), bare.B(64, 64), empty.R(64, 64), empty.G(64, 64), empty.B(64, 64), bare.rgba.size());
    const std::vector<bool> covered = Coverage(bare, empty);
    size_t coveredCount = 0;
    for (bool c : covered) coveredCount += c ? 1 : 0;
    std::printf("the cube covers %zu pixels\n", coveredCount);
    CHECK(coveredCount > 400 && coveredCount < kSize * kSize / 2);

    // ---- selected (primary), nothing in front
    view->SetHighlights({ Highlight{ static_cast<uint32_t>(cube.Id()), HighlightStyle::Primary } });
    const Picture selected = Draw(renderer, *view, scene, camera);
    int ringOrange = 0, ringCount = 0, farChanged = 0, insideChanged = 0, insideCount = 0;
    for (uint32_t y = 0; y < kSize; ++y)
        for (uint32_t x = 0; x < kSize; ++x)
        {
            const int d = DistanceToCovered(covered, x, y, 6);
            if (d == 1) { ringOrange += Orange(selected, bare, x, y) > 60 ? 1 : 0; ++ringCount; }
            if (d > 5) farChanged += selected.Difference(bare, x, y) > 6 ? 1 : 0;
            if (d == 0) { insideChanged += selected.Difference(bare, x, y); ++insideCount; }
        }
    std::printf("ring %d of %d orange; %d far pixels changed; inside changed by %.1f on average\n", ringOrange, ringCount, farChanged,
                insideCount ? static_cast<float>(insideChanged) / insideCount : 0.0f);
    CHECK(ringCount > 0 && ringOrange > ringCount * 8 / 10);          // around the cube: the outline
    CHECK(farChanged == 0);                                            // away from it: the picture as it was
    CHECK(insideCount > 0 && insideChanged == 0);                      // the cube itself: exactly as it was

    // ---- the wall in front of the left part: the outline there is fainter, the right part's is as before
    wall.Get<MeshRendererComponent>().visible = true;
    view->SetHighlights({});
    const Picture walled = Draw(renderer, *view, scene, camera);
    view->SetHighlights({ Highlight{ static_cast<uint32_t>(cube.Id()), HighlightStyle::Primary } });
    const Picture walledSelected = Draw(renderer, *view, scene, camera);
    // the outline's top edge: the first row above the cube's top, on the left (behind the wall) and on the right (in front)
    uint32_t top = kSize;
    for (uint32_t y = 0; y < kSize && top == kSize; ++y)
        if (covered[y * kSize + kSize / 2]) top = y;
    CHECK(top > 1 && top < kSize / 2);
    const uint32_t row = top - 1;
    int hiddenSum = 0, hiddenCount = 0, shownSum = 0, shownCount = 0;
    for (uint32_t x = 0; x < kSize; ++x)
    {
        if (!covered[(row + 1) * kSize + x]) continue;
        // behind the wall: the cube's top row looks different with the wall there (whichever side of the picture that is)
        const bool behind = walled.Difference(bare, x, row + 1) > 24 && walled.Difference(bare, x, row) > 24;
        const bool clear = walled.Difference(bare, x, row + 1) <= 6 && walled.Difference(bare, x, row) <= 6;
        const int o = Orange(walledSelected, walled, x, row);
        if (behind) { hiddenSum += o; ++hiddenCount; }
        if (clear) { shownSum += o; ++shownCount; }
    }
    // averages: a column right at the wall's edge has a visible neighbour within the outline's width
    const int hiddenOrange = hiddenCount ? hiddenSum / hiddenCount : 0, shownOrange = shownCount ? shownSum / shownCount : 0;
    CHECK(hiddenCount > 3 && shownCount > 3);
    std::printf("outline behind the wall %d (%d columns), in front %d (%d columns)\n", hiddenOrange, hiddenCount, shownOrange, shownCount);
    CHECK(shownOrange > 100);
    CHECK(hiddenOrange > 15 && hiddenOrange < shownOrange * 6 / 10);

    // ---- hover: another colour (white, not orange)
    wall.Get<MeshRendererComponent>().visible = false;
    view->SetHighlights({ Highlight{ static_cast<uint32_t>(cube.Id()), HighlightStyle::Hover } });
    const Picture hovered = Draw(renderer, *view, scene, camera);
    int hoverBlueUp = 0;
    for (uint32_t x = 0; x < kSize; ++x)
        if (covered[(row + 1) * kSize + x]) hoverBlueUp = std::max(hoverBlueUp, hovered.B(x, row) - bare.B(x, row));
    CHECK(hoverBlueUp > 100);

    // ---- no highlights, or one of something without a mesh: the plain picture
    view->SetHighlights({ Highlight{ static_cast<uint32_t>(light.Id()), HighlightStyle::Primary } });
    const Picture lampOnly = Draw(renderer, *view, scene, camera);
    view->SetHighlights({});
    const Picture none = Draw(renderer, *view, scene, camera);
    int lampChanged = 0, noneChanged = 0;
    for (uint32_t y = 0; y < kSize; ++y)
        for (uint32_t x = 0; x < kSize; ++x)
        {
            lampChanged += lampOnly.Difference(bare, x, y) > 6 ? 1 : 0;
            noneChanged += none.Difference(bare, x, y) > 6 ? 1 : 0;
        }
    CHECK(lampChanged == 0 && noneChanged == 0);

    // ---- something small in a corner, and something askew (turned under a parent that is ten times as wide): the outline is only looked for
    // around the thing, and must be whole
    {
        cube.Get<MeshRendererComponent>().visible = false;
        view->SetHighlights({});
        const Picture without = Draw(renderer, *view, scene, camera);
        Entity little = SceneFactory::CreateCube(scene, device, "Small", 0.3f, MaterialFactory::CreateLitMaterial("Small"));
        little.Get<TransformComponent>().position = { -1.9f, 1.7f, 0.0f };
        Entity wide = SceneFactory::CreateCube(scene, device, "Wide", 0.01f, MaterialFactory::CreateLitMaterial("Wide"));
        wide.Get<MeshRendererComponent>().visible = false;
        wide.Get<TransformComponent>().scale = { 10.0f, 1.0f, 1.0f };
        wide.Get<TransformComponent>().position = { 0.0f, 0.0f, -30.0f };
        Entity askew = SceneFactory::CreateCube(scene, device, "Askew", 1.0f, MaterialFactory::CreateLitMaterial("Askew"));
        CHECK(scene.SetParent(askew, wide));
        askew.Get<MeshRendererComponent>().mesh = Mesh::CreateCube(device, 1.4f);
        DirectX::XMStoreFloat4(&askew.Get<TransformComponent>().rotation, DirectX::XMQuaternionRotationRollPitchYaw(0.0f, 0.0f, 0.785398f));
        for (Entity thing : { little, askew })
        {
            little.Get<MeshRendererComponent>().visible = thing == little;
            askew.Get<MeshRendererComponent>().visible = thing == askew;
            view->SetHighlights({});
            const Picture plain = Draw(renderer, *view, scene, camera);
            const std::vector<bool> its = Coverage(plain, without);
            view->SetHighlights({ Highlight{ static_cast<uint32_t>(thing.Id()), HighlightStyle::Primary } });
            const Picture marked = Draw(renderer, *view, scene, camera);
            int around = 0, orange = 0;
            for (uint32_t y = 0; y < kSize; ++y)
                for (uint32_t x = 0; x < kSize; ++x)
                    if (DistanceToCovered(its, x, y, 2) == 1) { ++around; orange += Orange(marked, plain, x, y) > 60 ? 1 : 0; }
            std::printf("%s: %d of %d pixels around it are orange\n", thing == little ? "small" : "askew", orange, around);
            CHECK(around > 20 && orange > around * 9 / 10);
        }
        view->SetHighlights({});
        scene.DestroyEntity(little);
        scene.DestroyEntity(wide);
        cube.Get<MeshRendererComponent>().visible = true;
    }

    // ---- water: selecting it draws nothing over the picture (no outline, no tint: a sea fills the view, and a tint over a
    // see-through surface only greys it)
    {
        cube.Get<MeshRendererComponent>().visible = false;
        Entity water = scene.CreateEntity("Water");
        water.Add<WaterComponent>();
        MeshRendererComponent& surface = water.Add<MeshRendererComponent>();
        surface.mesh = Mesh::CreatePlane(device, 4.0f, 4.0f);
        surface.materials = { MaterialFactory::CreateWaterMaterial() };
        surface.castsShadows = false;
        DirectX::XMStoreFloat4(&water.Get<TransformComponent>().rotation, DirectX::XMQuaternionRotationRollPitchYaw(1.2f, 0.0f, 0.0f));   // tilted towards the camera
        view->SetHighlights({});
        const Picture plainWater = Draw(renderer, *view, scene, camera);
        view->SetHighlights({ Highlight{ static_cast<uint32_t>(water.Id()), HighlightStyle::Primary } });
        const Picture selectedWater = Draw(renderer, *view, scene, camera);
        int waterShown = 0, waterChanged = 0;
        for (uint32_t y = 0; y < kSize; ++y)
            for (uint32_t x = 0; x < kSize; ++x)
            {
                waterShown += plainWater.Difference(empty, x, y) > 6 ? 1 : 0;
                waterChanged += selectedWater.Difference(plainWater, x, y) > 6 ? 1 : 0;
            }
        std::printf("the water covers %d pixels; selecting it changes %d\n", waterShown, waterChanged);
        CHECK(waterShown > 400);
        CHECK(waterChanged == 0);
        scene.DestroyEntity(water);
        cube.Get<MeshRendererComponent>().visible = true;
    }

    // ---- one thing of a Scatter: a ring round it and nowhere else
    {
        cube.Get<MeshRendererComponent>().visible = false;
        Entity floor = SceneFactory::CreateCube(scene, device, "Floor", 1.0f, MaterialFactory::CreateLitMaterial("Floor"));
        floor.Get<TransformComponent>().scale = { 30.0f, 0.2f, 30.0f };
        floor.Get<TransformComponent>().position = { 0.0f, -2.0f, -8.0f };
        TransformSystem::Update(scene);
        Entity scatter = scene.CreateEntity("Scatter");
        ScatterItem bush = ScatterComponent::ItemOf("bush");
        bush.rules.clear();
        bush.spacing = 3.0f;
        ScatterComponent made;
        made.surfaces = { scene.GetUuid(floor) };
        made.AddItem(bush);
        scatter.Add<ScatterComponent>(std::move(made));
        std::shared_ptr<const FoliageModels> shapes;
        ScatterSystem::Finish(scene, shapes, device);
        const ScatterComponent& s = scatter.Get<ScatterComponent>();
        // the one nearest to the middle of the picture
        ScatterThing chosen;
        float best = FLT_MAX;
        size_t all = 0;
        if (scatter.Runtime<ScatterComponent>().placed)
            for (const ScatterPatch& p : scatter.Runtime<ScatterComponent>().placed->patches)
                for (const auto& tile : p.tiles)
                    for (size_t i = 0; tile && !tile->ids.empty() && i < tile->ids[0].size(); ++i, ++all)
                    {
                        const DirectX::XMFLOAT4X4& m = tile->matrices[0][i];
                        const float d = std::hypot(m._41, m._43 + 3.0f);
                        if (d < best) { best = d; chosen = { p.surface, p.item, tile->ids[0][i], 0 }; }
                    }
        CHECK(all > 20 && chosen);
        const auto things = [&](HighlightStyle style) { return std::vector<HighlightedThing>{ { static_cast<uint32_t>(scatter.Id()), chosen, style } }; };
        view->SetHighlights({});
        const Picture plain = Draw(renderer, *view, scene, camera);
        view->SetHighlightedThings(things(HighlightStyle::Primary));
        const Picture one = Draw(renderer, *view, scene, camera);
        view->SetHighlightedThings({});
        const Picture after = Draw(renderer, *view, scene, camera);
        // the thing's box in the picture and the outline's width more
        ScatterEditing::Standing stands;
        CHECK(ScatterEditing::Find(scatter, chosen, stands));
        const DirectX::XMFLOAT4X4 lookView = camera->GetViewMatrix4X4(), lookProjection = camera->GetProjection4X4();
        float x0 = FLT_MAX, y0 = FLT_MAX, x1 = -FLT_MAX, y1 = -FLT_MAX;
        for (const FoliagePart& part : shapes->Shape("bush")->parts)
        {
            const auto& b = part.mesh->GetBoundingBox();
            for (int c = 0; c < 8; ++c)
            {
                DirectX::XMFLOAT3 q{ c & 1 ? b.max.x : b.min.x, c & 2 ? b.max.y : b.min.y, c & 4 ? b.max.z : b.min.z };
                DirectX::XMStoreFloat3(&q, DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&q), DirectX::XMLoadFloat4x4(&part.local) * DirectX::XMLoadFloat4x4(&stands.world)
                                                                                  * DirectX::XMLoadFloat4x4(&lookView) * DirectX::XMLoadFloat4x4(&lookProjection)));
                const float px = (q.x * 0.5f + 0.5f) * kSize, py = (0.5f - q.y * 0.5f) * kSize;
                x0 = std::min(x0, px); x1 = std::max(x1, px);
                y0 = std::min(y0, py); y1 = std::max(y1, py);
            }
        }
        CHECK(x1 - x0 < kSize / 2 && y1 - y0 < kSize / 2);          // (not the whole picture: 'elsewhere' means something)
        int ring = 0, elsewhere = 0, left = 0;
        for (uint32_t y = 0; y < kSize; ++y)
            for (uint32_t x = 0; x < kSize; ++x)
            {
                if (after.Difference(plain, x, y) > 6) ++left;
                if (one.Difference(plain, x, y) <= 6) continue;
                if (x + 4.0f >= x0 && x <= x1 + 4.0f && y + 4.0f >= y0 && y <= y1 + 4.0f) ring += Orange(one, plain, x, y) > 60 ? 1 : 0;
                else ++elsewhere;
            }
        std::printf("one of %zu scattered things: %d outline pixels round it, %d elsewhere\n", all, ring, elsewhere);
        CHECK(ring > 20);
        CHECK(elsewhere == 0);
        CHECK(left == 0);                                            // no longer chosen: the plain picture
        scene.DestroyEntity(scatter);
        scene.DestroyEntity(floor);
    }

    std::printf(fails ? "selection_outline_tests: %d check(s) failed\n" : "selection_outline_tests: all passed\n", fails);
    DestroyWindow(window);
    return fails ? 1 : 0;
}
