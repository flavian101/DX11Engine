// LinesPass: lines in the world over a view's picture. A real render, the pixels read back: a line is where it should be and in its own
// colour whatever the exposure, faint behind a cube, not lost on the cube's own surface, drawn in many places at once, and gone when the
// view has none. In perspective and from an orthographic camera.
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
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
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <windows.h>

using namespace DXEngine;
using namespace DirectX;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    constexpr uint32_t kSize = 129;                        // the middle is a pixel
    struct Picture
    {
        std::vector<uint8_t> rgba;
        const uint8_t* At(int x, int y) const { return &rgba[(static_cast<size_t>(y) * kSize + x) * 4]; }
        // the greenest pixel within one of (x, y): green above the other two
        int Green(int x, int y) const
        {
            int best = -255;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) { const uint8_t* p = At(x + dx, y + dy); best = std::max(best, p[1] - std::max<int>(p[0], p[2])); }
            return best;
        }
        int CountGreen(int least) const
        {
            int n = 0;
            for (size_t i = 0; i < rgba.size(); i += 4) n += rgba[i + 1] - std::max(rgba[i], rgba[i + 2]) >= least ? 1 : 0;
            return n;
        }
    };

    Picture Draw(Renderer& renderer, RenderView& view, Scene& scene, const std::shared_ptr<Camera>& camera)
    {
        TransformSystem::Update(scene);
        camera->GetViewMatrix4X4();
        camera->GetProjection4X4();
        renderer.Render(view, &scene, camera);
        Picture p;
        renderer.GetDevice()->ReadTexture(view.GetTexture(), 0, 0, p.rgba);
        renderer.Present();
        if (p.rgba.size() < kSize * kSize * 4) p.rgba.assign(kSize * kSize * 4, 0);
        return p;
    }
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "lines test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }

    Scene scene;
    SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.3f, -1.0f, -0.4f }, { 1, 1, 1 }, 2.0f);
    auto grey = MaterialFactory::CreateLitMaterial("grey");
    grey->SetDiffuseColor({ 0.5f, 0.5f, 0.5f, 1.0f });
    Entity cube = SceneFactory::CreateCube(scene, renderer.GetDevice(), "Cube", 2.0f, grey);        // -1 .. 1: its front is at z = 1

    auto camera = std::make_shared<Camera>();
    camera->SetProjectionParams(0.9f, 1.0f, 0.1f, 200.0f);
    camera->SetPosition({ 0, 0, 6 });
    camera->SetRotation({ 0, 0, 0 });                       // looking down -z
    auto view = renderer.CreateView("lines");
    view->SetSize(static_cast<int>(kSize), static_cast<int>(kSize));
    view->SetAntiAliasing(AntiAliasing::Off);          // pictures are compared pixel for pixel (temporal anti-aliasing: anti_aliasing_tests)
    view->SetClearColor(0, 0, 0);

    // one line from -1 to 1 along x, put in three places: in front of the cube, on its front face, behind it
    const auto line = std::make_shared<const std::vector<XMFLOAT3>>(std::vector<XMFLOAT3>{ { -1, 0, 0 }, { 1, 0, 0 } });
    const auto at = [&](float width, float y, float z)
    {
        DrawnLines l{ line, {}, { 0.0f, 1.0f, 0.0f, 1.0f } };
        XMStoreFloat4x4(&l.world, XMMatrixScaling(width, 1, 1) * XMMatrixTranslation(0, y, z));
        return l;
    };
    for (const bool orthographic : { false, true })
    {
        camera->SetOrthographic(orthographic);
        const Picture plain = Draw(renderer, *view, scene, camera);
        CHECK(plain.CountGreen(20) == 0);

        // where a height at a depth is in the picture (both cameras look straight ahead)
        const auto row = [&](float y, float z)
        {
            const XMVECTOR clip = XMVector4Transform(XMVectorSet(0, y, z, 1), camera->GetViewMatrix() * camera->GetProjectionMatrix());
            return static_cast<int>((0.5f - XMVectorGetY(clip) / XMVectorGetW(clip) * 0.5f) * kSize);
        };
        const int middle = kSize / 2;
        view->SetLines({ at(0.5f, 0.5f, 1.5f), at(1.0f, 0.0f, 1.0f), at(5.0f, -0.4f, -1.5f) });
        const Picture lined = Draw(renderer, *view, scene, camera);
        const int front = lined.Green(middle, row(0.5f, 1.5f)), face = lined.Green(middle, row(0.0f, 1.0f)), behind = lined.Green(middle, row(-0.4f, -1.5f));
        const int beside = lined.Green(6, row(-0.4f, -1.5f));
        int gaps = 0;                                      // on the cube's own face: whole, not half lost in it
        for (int x = middle - 10; x <= middle + 10; ++x) gaps += lined.Green(x, row(0.0f, 1.0f)) > 200 ? 0 : 1;
        std::printf("%s: green in front %d, on the face %d (%d gaps), behind the cube %d, beside it %d\n", orthographic ? "orthographic" : "perspective", front, face, gaps, behind, beside);
        CHECK(front > 200 && face > 200 && gaps == 0 && beside > 200);
        CHECK(behind > 15 && behind < 100);

        // away from the lines nothing changed
        int changed = 0;
        for (uint32_t y = 0; y < kSize; ++y)
            for (uint32_t x = 0; x < kSize; ++x)
            {
                const int iy = static_cast<int>(y);
                if (std::abs(iy - row(0.5f, 1.5f)) <= 2 || std::abs(iy - row(0.0f, 1.0f)) <= 2 || std::abs(iy - row(-0.4f, -1.5f)) <= 2) continue;
                for (int k = 0; k < 3; ++k) changed += std::abs(lined.At(x, y)[k] - plain.At(x, y)[k]) > 3 ? 1 : 0;
            }
        CHECK(changed == 0);

        // more places than the first buffer holds, other points, points that are gone, then none
        std::vector<DrawnLines> many;
        for (int i = 0; i < 300; ++i) many.push_back(at(4.0f, -3.0f + i * 0.02f, 1.5f));
        const auto other = std::make_shared<const std::vector<XMFLOAT3>>(std::vector<XMFLOAT3>{ { 0, -1, 0 }, { 0, 1, 0 }, { 0.5f, -1, 0 }, { 0.5f, 1, 0 } });
        DrawnLines upright = at(1.0f, 0.0f, 1.5f);
        upright.points = other;
        view->SetLines({ upright });
        const int narrow = Draw(renderer, *view, scene, camera).CountGreen(200);
        many.push_back(upright);
        view->SetLines(many);
        CHECK(Draw(renderer, *view, scene, camera).CountGreen(200) > narrow + static_cast<int>(kSize) * 30 && narrow > 40);
        view->SetLines({ DrawnLines{}, DrawnLines{ std::make_shared<const std::vector<XMFLOAT3>>(), {}, {} } });
        CHECK(Draw(renderer, *view, scene, camera).CountGreen(20) == 0);
        view->SetLines({});
        const Picture none = Draw(renderer, *view, scene, camera);
        int left = 0;
        for (size_t i = 0; i < none.rgba.size(); ++i) left += std::abs(none.rgba[i] - plain.rgba[i]) > 2 ? 1 : 0;
        CHECK(left == 0);
    }
    (void)cube;
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
